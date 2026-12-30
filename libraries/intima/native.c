#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#ifdef __linux__
#include <sched.h>
#endif

// Only fixed-width counts cross the boundary. The host headers own the
// statvfs layout, including padding and the filesystem counter widths.
_Static_assert(sizeof(fsblkcnt_t) <= sizeof(uint64_t), "block count width");
_Static_assert(sizeof(fsfilcnt_t) <= sizeof(uint64_t), "file count width");

int intima_capacity(int fd, uint64_t *out, size_t count) {
    if (count != 8) {
        errno = EINVAL;
        return -1;
    }
    struct statvfs info;
    if (fstatvfs(fd, &info) < 0) return -1;
    out[0] = info.f_bsize;
    out[1] = info.f_frsize;
    out[2] = info.f_blocks;
    out[3] = info.f_bfree;
    out[4] = info.f_bavail;
    out[5] = info.f_files;
    out[6] = info.f_ffree;
    out[7] = info.f_favail;
    return 0;
}

_Static_assert(sizeof(struct pollfd) == 8 && offsetof(struct pollfd, fd) == 0 &&
               offsetof(struct pollfd, events) == 4 && offsetof(struct pollfd, revents) == 6,
               "pollfd layout");

int intima_poll(struct pollfd *entries, size_t count, int timeout_ms) {
    if (count > INT_MAX || (size_t)(nfds_t)count != count) {
        errno = EINVAL;
        return -1;
    }
    return poll(entries, (nfds_t)count, timeout_ms);
}

// Each input is borrowed for this call only. POSIX uses void * for iov_base
// because readv shares this layout; writev only reads the payloads.
int64_t intima_writev(int32_t fd, int32_t count,
    const uint8_t *a, size_t na, const uint8_t *b, size_t nb,
    const uint8_t *c, size_t nc, const uint8_t *d, size_t nd,
    const uint8_t *e, size_t ne, const uint8_t *f, size_t nf,
    const uint8_t *g, size_t ng, const uint8_t *h, size_t nh,
    const uint8_t *i, size_t ni, const uint8_t *j, size_t nj,
    const uint8_t *k, size_t nk, const uint8_t *l, size_t nl,
    const uint8_t *m, size_t nm, const uint8_t *n, size_t nn,
    const uint8_t *o, size_t no, const uint8_t *p, size_t np) {
    const struct iovec parts[] = {
        {(void *)a, na}, {(void *)b, nb}, {(void *)c, nc}, {(void *)d, nd},
        {(void *)e, ne}, {(void *)f, nf}, {(void *)g, ng}, {(void *)h, nh},
        {(void *)i, ni}, {(void *)j, nj}, {(void *)k, nk}, {(void *)l, nl},
        {(void *)m, nm}, {(void *)n, nn}, {(void *)o, no}, {(void *)p, np},
    };
    if (count < 1 || (size_t)count > sizeof(parts) / sizeof(parts[0])) {
        errno = EINVAL;
        return -1;
    }
    return writev(fd, parts, count);
}

#ifdef __linux__
// pid zero refers to the calling thread. Ask for the complete mask; the
// kernel rejects a short buffer. Never truncate to a fixed CPU count.
int intima_affinity(uint8_t *out, size_t count) {
    if (count == 0 || count > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    size_t bytes = CPU_ALLOC_SIZE(count);
    cpu_set_t *set = CPU_ALLOC(count);
    if (!set) {
        errno = ENOMEM;
        return -1;
    }
    CPU_ZERO_S(bytes, set);
    if (sched_getaffinity(0, bytes, set) < 0) {
        int saved = errno;
        CPU_FREE(set);
        errno = saved;
        return -1;
    }
    for (size_t i = 0; i < count; ++i) out[i] = CPU_ISSET_S(i, bytes, set) != 0;
    CPU_FREE(set);
    return 0;
}
#endif
