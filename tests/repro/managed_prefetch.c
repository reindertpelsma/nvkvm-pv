// ABOUTME: Exercise CUDA 13 prefetch hints on pinned managed ranges.
// ABOUTME: Synchronize after each hint and check CPU visibility of GPU writes.
#include <cuda_runtime_api.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(call) do { cudaError_t err = (call); if (err != cudaSuccess) { \
    fprintf(stderr, "%s failed (%s)\n", #call, cudaGetErrorName(err)); return 1; } } while (0)

int main(void)
{
    const size_t size = 16u << 20;
    unsigned char *p;
    struct cudaMemLocation gpu = { .type = cudaMemLocationTypeDevice, .id = 0 };
    struct cudaMemLocation cpu = { .type = cudaMemLocationTypeHost, .id = 0 };
    CHECK(cudaSetDevice(0));
    CHECK(cudaMallocManaged((void **)&p, size, cudaMemAttachGlobal));
    for (unsigned round = 1; round <= 10; round++) {
        CHECK(cudaMemPrefetchAsync(p, size, gpu, 0, 0));
        CHECK(cudaDeviceSynchronize());
        CHECK(cudaMemset(p, round, size));
        CHECK(cudaDeviceSynchronize());
        CHECK(cudaMemPrefetchAsync(p, size, cpu, 0, 0));
        CHECK(cudaDeviceSynchronize());
        for (size_t i = 0; i < size; i++) {
            if (p[i] != round) {
                fprintf(stderr, "Mismatch at byte %zu in round %u\n", i, round);
                return 1;
            }
        }
    }
    CHECK(cudaFree(p));
    puts("PASS managed prefetch and readback");
    return 0;
}
