/*
 * large_pin_test.c — pinned host memory above 2 GiB.
 *
 *     gcc -O2 -o large_pin_test large_pin_test.c -ldl
 *     ./large_pin_test <GiB> [rounds]
 *
 * Allocates one block with cuMemHostAlloc and registers another (ordinary
 * private memory, filled BEFORE the call, so the relocation has to carry the
 * data).  The CPU writes the address of every word into it, the GPU copies it
 * out and back, and the CPU checks every word.  Then the GPU overwrites it and
 * the CPU checks that it sees that.  An allocation that succeeds but shows the
 * GPU different pages is the failure worth catching.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>

#define STEP (256UL << 20)
typedef unsigned long long dptr;
static int (*Init)(unsigned), (*CtxCreate)(void **, unsigned, int);
static int (*HostAlloc)(void **, size_t, unsigned), (*HostFree)(void *);
static int (*HostReg)(void *, size_t, unsigned), (*HostUnreg)(void *);
static int (*MemAlloc)(dptr *, size_t), (*HtoD)(dptr, const void *, size_t);
static int (*DtoH)(void *, dptr, size_t), (*Memset)(dptr, unsigned, size_t);

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void need(const char *what, int rc)
{
	if (rc) {
		printf("FAIL: %s returned %d\n", what, rc);
		exit(1);
	}
}

static void fill(uint64_t *p, size_t len)
{
	for (size_t i = 0; i < len / 8; i++)
		p[i] = i * 0x9E3779B97F4A7C15ULL + 1;
}

static void check(const char *name, uint64_t *p, size_t len, dptr dev, uint64_t *back)
{
	size_t bad = 0;

	for (size_t o = 0; o < len; o += STEP) {
		size_t n = len - o < STEP ? len - o : STEP;

		need("cuMemcpyHtoD", HtoD(dev, (char *)p + o, n));
		need("cuMemcpyDtoH", DtoH(back, dev, n));
		for (size_t i = 0; i < n / 8; i++)
			bad += back[i] != (o / 8 + i) * 0x9E3779B97F4A7C15ULL + 1;
		need("cuMemsetD32", Memset(dev, 0xA5000000u + (unsigned)(o / STEP), n / 4));
		need("cuMemcpyDtoH into the block", DtoH((char *)p + o, dev, n));
	}
	for (size_t i = 0; i < len / 4; i++)
		bad += ((uint32_t *)p)[i] != 0xA5000000u + (unsigned)(i * 4 / STEP);
	if (bad) {
		printf("FAIL: %s: %zu wrong words\n", name, bad);
		exit(1);
	}
	printf("ok   %s: GPU and CPU see the same memory\n", name);
}

int main(int argc, char **argv)
{
	size_t len = (size_t)(atof(argc > 1 ? argv[1] : "3") * (1UL << 30)) & ~4095UL;
	int rounds = argc > 2 ? atoi(argv[2]) : 1;
	void *h = dlopen("libcuda.so.1", RTLD_NOW), *ctx, *p;
	uint64_t *back = malloc(STEP);
	dptr dev;
	double t;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!h || !back)
		return 2;
#define S(v, n) *(void **)&v = dlsym(h, n)
	S(Init, "cuInit"); S(CtxCreate, "cuCtxCreate_v2");
	S(HostAlloc, "cuMemHostAlloc"); S(HostFree, "cuMemFreeHost");
	S(HostReg, "cuMemHostRegister_v2"); S(HostUnreg, "cuMemHostUnregister");
	S(MemAlloc, "cuMemAlloc_v2"); S(HtoD, "cuMemcpyHtoD_v2");
	S(DtoH, "cuMemcpyDtoH_v2"); S(Memset, "cuMemsetD32_v2");
	need("cuInit", Init(0));
	need("cuCtxCreate", CtxCreate(&ctx, 0, 0));
	need("cuMemAlloc", MemAlloc(&dev, STEP));

	for (int r = 0; r < rounds; r++) {
		t = now();
		need("cuMemHostAlloc", HostAlloc(&p, len, 0));
		printf("cuMemHostAlloc %.2f GiB: %.1f s\n", len / 1073741824.0, now() - t);
		fill(p, len);
		check("cuMemHostAlloc", p, len, dev, back);
		t = now();
		need("cuMemFreeHost", HostFree(p));
		printf("cuMemFreeHost: %.1f s\n", now() - t);

		p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED)
			return 2;
		fill(p, len);
		t = now();
		need("cuMemHostRegister", HostReg(p, len, 0));
		printf("cuMemHostRegister %.2f GiB: %.1f s\n", len / 1073741824.0, now() - t);
		check("cuMemHostRegister", p, len, dev, back);
		need("cuMemHostUnregister", HostUnreg(p));
		munmap(p, len);
	}
	printf("PASS\n");
	return 0;
}
