// ABOUTME: Reserve a fixed GPU budget per QEMU process on one Linux host.
// ABOUTME: One lockable byte per MiB in an administrator-sized pool file.
#ifndef NVKVM_VRAM_H
#define NVKVM_VRAM_H
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <fcntl.h>
#include <glib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static inline int vram_lease(const char *path, uint32_t mib)
{
    struct stat st;
    int fd = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX) || fstat(fd, &st))
        goto fail;
    if (!S_ISREG(st.st_mode) || !mib || st.st_size > 1048576) {
        errno = EINVAL;
        goto fail;
    }
    /* A lease can span holes left by VMs that stopped out of order. */
    off_t pos = 0;
    while (mib && pos < st.st_size) {
        struct flock busy = { .l_type = F_WRLCK, .l_whence = SEEK_SET,
                              .l_start = pos, .l_len = st.st_size - pos };
        if (fcntl(fd, F_OFD_GETLK, &busy))
            goto fail;
        off_t end = busy.l_type == F_UNLCK ? st.st_size : busy.l_start;
        if (end > pos) {
            struct flock take = { .l_type = F_WRLCK, .l_whence = SEEK_SET,
                                  .l_start = pos, .l_len = MIN(end - pos, mib) };
            if (fcntl(fd, F_OFD_SETLK, &take))
                goto fail;
            mib -= take.l_len;
        }
        if (busy.l_type == F_UNLCK || !busy.l_len)
            break;
        pos = busy.l_start + busy.l_len;
    }
    if (mib) {
        errno = ENOSPC;
        goto fail;
    }
    if (flock(fd, LOCK_UN))
        goto fail;
    return fd;
fail: {
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}
}

// NVIDIA 595.91.07, x86-64. Layouts measured with vidmem_extract.py.
// Objects can have aliases across clients. Charge until the last alias dies.
typedef struct {
    uint64_t bytes;
    unsigned refs;
} VramCharge;

typedef struct {
    uint32_t owner, client, parent, handle;
    VramCharge *charge;
} VramObject;

typedef struct {
    GMutex lock;
    uint64_t limit, used, peak, refused;
    GArray *objects;
} VramPool;

typedef struct {
    uint32_t owner, nr, *p, *aux, len;
    size_t aux_len;
    uint64_t pending;
    void *size;
} VramRequest;

static inline uint64_t vram_read(const void *p)
{
    uint64_t n;
    memcpy(&n, p, sizeof n);
    return n;
}

static inline void vram_remove(VramPool *v, unsigned i)
{
    VramCharge *c = g_array_index(v->objects, VramObject, i).charge;
    if (c && --c->refs == 0) {
        v->used -= c->bytes;
        g_free(c);
    }
    g_array_remove_index_fast(v->objects, i);
}

static inline void vram_exit(VramPool *v, uint32_t owner)
{
    if (!v->limit)
        return;
    g_mutex_lock(&v->lock);
    if (v->objects) {
        for (unsigned i = v->objects->len; i-- > 0;)
            if (g_array_index(v->objects, VramObject, i).owner == owner)
                vram_remove(v, i);
    }
    g_mutex_unlock(&v->lock);
}

static inline void vram_destroy(VramPool *v)
{
    if (v->objects) {
        while (v->objects->len)
            vram_remove(v, v->objects->len - 1);
        g_array_free(v->objects, TRUE);
    }
    g_mutex_clear(&v->lock);
}

static inline bool vram_begin(VramPool *v, VramRequest *r, uint32_t owner,
                              unsigned nr, void *top, size_t len,
                              void *nested, size_t aux_len)
{
    uint32_t *p = top, *aux = nested;
    unsigned status;
    *r = (VramRequest){ .owner = owner, .nr = nr, .p = p, .len = len,
                        .aux = aux, .aux_len = aux_len };
    if (!v->limit || !p)
        return true;
    if (nr == 0x2b && len >= 32 && p[3] == 0x40) {
        status = len >= 44 ? 10 : 7;
        if (!aux || aux_len < 72) {
            p[status] = 0x1f;
            return false;
        }
        if ((aux[6] & (3U << 25)) || (aux[2] & 0x80000))
            return true;
        r->size = aux + 16;
    } else if (nr == 0x4a && len >= 184 && p[2] == 2) {
        status = 5;
        if ((p[14] & (3U << 25)) || (p[13] & 0x80000))
            return true;
        r->size = p + 22;
    } else {
        return true;
    }
    uint64_t bytes = vram_read(r->size);
    g_mutex_lock(&v->lock);
    bool ok = v->used <= v->limit && bytes <= v->limit - v->used;
    if (ok) {
        v->used += bytes;
        r->pending = bytes;
    } else {
        p[status] = 0x51; // NV_ERR_NO_MEMORY
        v->refused++;
    }
    g_mutex_unlock(&v->lock);
    return ok;
}

static inline void vram_free_tree(VramPool *v, uint32_t client, uint32_t root)
{
    if (!root || !v->objects)
        return;
    GArray *queue = g_array_new(FALSE, FALSE, sizeof(uint32_t));
    g_array_append_val(queue, root);
    for (unsigned k = 0; k < queue->len; k++) {
        uint32_t handle = g_array_index(queue, uint32_t, k);
        for (unsigned i = v->objects->len; i-- > 0;) {
            VramObject o = g_array_index(v->objects, VramObject, i);
            if (o.client != client || (o.handle != handle && o.parent != handle))
                continue;
            if (o.handle != handle && o.handle)
                g_array_append_val(queue, o.handle);
            vram_remove(v, i);
        }
    }
    g_array_free(queue, TRUE);
}

static inline void vram_info(VramPool *v, VramRequest *r)
{
    uint32_t *a = r->aux;
    if (!a || r->aux_len < 4 || r->len < 32)
        return;
    uint32_t cmd = r->p[2];
    unsigned start = cmd == 0x20801303 ? 1 : 4;
    if (cmd != 0x20801303 && cmd != 0x20801301)
        return;
    uint64_t left = v->limit - MIN(v->limit, v->used);
    for (unsigned i = 0; i < MIN(a[0], 128U); i++) {
        unsigned j = start + 2*i;
        if ((j+2)*4 > r->aux_len)
            break;
        switch (a[j]) {
        case 7: case 8: case 9: case 10: case 0x20:
            a[j+1] = MIN(a[j+1], v->limit >> 10);
            break;
        case 0x16: case 0x12: case 0x3c:
            a[j+1] = MIN(a[j+1], left >> 10);
            break;
        }
    }
}

static inline void vram_end(VramPool *v, VramRequest *r, bool success)
{
    if (!v->limit || !r->p)
        return;
    g_mutex_lock(&v->lock);
    v->used -= r->pending;
    uint32_t *p = r->p;
    if (success && r->nr == 0x2a) {
        vram_info(v, r);
    } else if (success && r->nr == 0x29 && r->len >= 16) {
        vram_free_tree(v, p[0], p[2]);
    } else if (success && r->nr == 0x34 && r->len >= 28 && v->objects) {
        for (unsigned i = 0; i < v->objects->len; i++) {
            VramObject src = g_array_index(v->objects, VramObject, i);
            if (src.client == p[3] && src.handle == p[4] && src.charge) {
                VramObject dest = {r->owner, p[0], p[1], p[2], src.charge};
                src.charge->refs++;
                g_array_append_val(v->objects, dest);
                break;
            }
        }
    } else if (success && (r->size || (r->nr == 0x2b && r->len >= 32 && p[0]))) {
        if (!v->objects)
            v->objects = g_array_new(FALSE, FALSE, sizeof(VramObject));
        VramObject o = { r->owner, p[0], p[1], p[r->nr == 0x2b ? 2 : 11], NULL };
        if (r->size) {
            o.charge = g_new0(VramCharge, 1);
            o.charge->refs = 1;
            o.charge->bytes = MAX(vram_read(r->size), r->pending);
            v->used += o.charge->bytes;
            v->peak = MAX(v->peak, v->used);
        }
        g_array_append_val(v->objects, o);
    }
    g_mutex_unlock(&v->lock);
}
#endif
