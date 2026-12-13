// ABOUTME: Exercise host admission, fragmented budgets and automatic release.
// ABOUTME: Use real Linux open-file-description locks and driver replies.
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include "../../src/qemu/nvkvm_vram.h"

int main(void)
{
    char path[] = "/tmp/vram-test-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && ftruncate(fd, 9216) == 0);
    int a = vram_lease(path, 4096);
    int b = vram_lease(path, 1536);
    int c = vram_lease(path, 3584);
    assert(a >= 0 && b >= 0 && c >= 0);
    assert(vram_lease(path, 1) == -1 && errno == ENOSPC);
    close(a);
    close(c);
    /* A failed request must release the partial lease across both holes. */
    assert(vram_lease(path, 7681) == -1 && errno == ENOSPC);
    int joined = vram_lease(path, 7680);
    assert(joined >= 0);
    close(joined);
    close(b);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid)
        _exit(vram_lease(path, 9216) < 0);
    int status;
    assert(waitpid(pid, &status, 0) == pid && status == 0);
    int after = vram_lease(path, 9216);
    assert(after >= 0);
    close(after);
    close(fd);
    unlink(path);
    VramPool pool = { .limit = 1024 * 1048576ULL };
    uint32_t p[12] = {1, 1, 2, 0x40}, aux[32] = {0};
    aux[16] = 640 * 1048576;
    VramRequest a1 = {0}, a2 = {0};
    assert(vram_begin(&pool, &a1, 1, 0x2b, p, sizeof p, aux, sizeof aux));
    assert(!vram_begin(&pool, &a2, 2, 0x2b, p, sizeof p, aux, sizeof aux));
    assert(p[10] == 0x51);
    vram_end(&pool, &a1, false);
    assert(pool.used == 0);
    p[10] = 0;
    assert(vram_begin(&pool, &a1, 1, 0x2b, p, sizeof p, aux, sizeof aux));
    vram_end(&pool, &a1, true);
    assert(pool.used == 640 * 1048576ULL);
    uint32_t info[8] = {1, 2, 0x20801303};
    uint32_t list[] = {3, 7, 10485760, 0x16, 9876543, 0x11, 5000000};
    assert(vram_begin(&pool, &a2, 1, 0x2a, info, sizeof info, list, sizeof list));
    vram_end(&pool, &a2, true);
    assert(list[2] == 1048576 && list[4] == 384 * 1024 && list[6] == 5000000);
    uint32_t dup[] = {3, 3, 4, 1, 2, 0, 0};
    assert(vram_begin(&pool, &a2, 2, 0x34, dup, sizeof dup, NULL, 0));
    vram_end(&pool, &a2, true);
    vram_exit(&pool, 1);
    assert(pool.used == 640 * 1048576ULL);
    uint32_t release[] = {3, 3, 4, 0};
    assert(vram_begin(&pool, &a2, 2, 0x29, release, sizeof release, NULL, 0));
    vram_end(&pool, &a2, true);
    assert(pool.used == 0);
    uint32_t heap[46] = {5, 6, 2, [11] = 7, [22] = 64 * 1048576};
    assert(vram_begin(&pool, &a2, 3, 0x4a, heap, sizeof heap, NULL, 0));
    vram_end(&pool, &a2, true);
    assert(pool.used == 64 * 1048576ULL);
    vram_exit(&pool, 3);
    assert(pool.used == 0);
    /* An exact fit succeeds. Only a successful parent free returns it. */
    aux[16] = pool.limit;
    assert(vram_begin(&pool, &a1, 1, 0x2b, p, sizeof p, aux, sizeof aux));
    vram_end(&pool, &a1, true);
    assert(pool.used == pool.limit);
    release[0] = release[2] = 1;
    assert(vram_begin(&pool, &a2, 1, 0x29, release, sizeof release, NULL, 0));
    vram_end(&pool, &a2, false);
    assert(pool.used == pool.limit);
    assert(vram_begin(&pool, &a2, 1, 0x29, release, sizeof release, NULL, 0));
    vram_end(&pool, &a2, true);
    assert(pool.used == 0 && pool.objects->len == 0);
    vram_destroy(&pool);
    puts("test_vram passed");
    return 0;
}
