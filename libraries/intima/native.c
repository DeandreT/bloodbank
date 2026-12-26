#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/statvfs.h>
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
