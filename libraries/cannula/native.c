#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#if !defined(__linux__) || !defined(__x86_64__) || !defined(__LP64__)
#error "cannula requires Linux x86-64 LP64"
#endif

// Refuse a different data model before any output buffer crosses the boundary.
#define SHAPE(T, S, A) _Static_assert(sizeof(T) == S && _Alignof(T) == A, #T)
#define FIELD(T, F, N) _Static_assert(offsetof(T, F) == N, #T "." #F)
SHAPE(int, 4, 4);
SHAPE(long, 8, 8);
SHAPE(size_t, 8, 8);
SHAPE(off_t, 8, 8);
SHAPE(pid_t, 4, 4);
SHAPE(uid_t, 4, 4);
SHAPE(gid_t, 4, 4);
SHAPE(struct stat, 144, 8);
FIELD(struct stat, st_ino, 8);
FIELD(struct stat, st_nlink, 16);
FIELD(struct stat, st_mode, 24);
FIELD(struct stat, st_uid, 28);
FIELD(struct stat, st_gid, 32);
FIELD(struct stat, st_rdev, 40);
FIELD(struct stat, st_size, 48);
FIELD(struct stat, st_blksize, 56);
FIELD(struct stat, st_blocks, 64);
FIELD(struct stat, st_atim, 72);
FIELD(struct stat, st_mtim, 88);
FIELD(struct stat, st_ctim, 104);
SHAPE(struct pollfd, 8, 4);
SHAPE(nfds_t, 8, 8);
FIELD(struct pollfd, fd, 0);
FIELD(struct pollfd, events, 4);
FIELD(struct pollfd, revents, 6);
SHAPE(struct timespec, 16, 8);
FIELD(struct timespec, tv_nsec, 8);
SHAPE(struct rlimit, 16, 8);
FIELD(struct rlimit, rlim_max, 8);
SHAPE(sigset_t, 128, 8);
SHAPE(struct sigaction, 152, 8);
FIELD(struct sigaction, sa_mask, 8);
FIELD(struct sigaction, sa_flags, 136);
FIELD(struct sigaction, sa_restorer, 144);
_Static_assert(EAGAIN == 11 && EWOULDBLOCK == EAGAIN && EINTR == 4, "errno");
_Static_assert(O_NONBLOCK == 2048 && O_CLOEXEC == 524288 && O_PATH == 2097152, "open");
_Static_assert(F_DUPFD_CLOEXEC == 1030 && F_GETFL == 3 && F_SETFD == 2, "fcntl");
_Static_assert(POLLIN == 1 && POLLHUP == 16 && POLLNVAL == 32, "poll");
_Static_assert(POLLPRI == 2 && POLLOUT == 4 && POLLERR == 8 && POLLRDHUP == 8192, "events");
_Static_assert(ST_RDONLY == 1 && ST_NOSUID == 2 && ST_NODEV == 4 && ST_NOEXEC == 8, "mount flags");
_Static_assert(RLIMIT_NOFILE == 7 && RLIM_INFINITY == UINT64_MAX, "limits");
_Static_assert(SOCK_NONBLOCK == O_NONBLOCK && SOCK_CLOEXEC == O_CLOEXEC, "socket");

// Only the eleven standard fields cross the boundary. The trailing extension
// and spare words vary by system header revision.
SHAPE(struct statvfs, 112, 8);
#define VFS_FIELD(F, N) \
    FIELD(struct statvfs, F, N); \
    _Static_assert(_Generic(((struct statvfs *)0)->F, uint64_t: 1, default: 0), #F)
VFS_FIELD(f_bsize, 0);
VFS_FIELD(f_frsize, 8);
VFS_FIELD(f_blocks, 16);
VFS_FIELD(f_bfree, 24);
VFS_FIELD(f_bavail, 32);
VFS_FIELD(f_files, 40);
VFS_FIELD(f_ffree, 48);
VFS_FIELD(f_favail, 56);
VFS_FIELD(f_fsid, 64);
VFS_FIELD(f_flag, 72);
VFS_FIELD(f_namemax, 80);

static int read_volume(int fd, struct statvfs *v, void *out) {
    if (fstatvfs(fd, v) < 0) return -1;
    memcpy(out, v, offsetof(struct statvfs, f_namemax) + sizeof v->f_namemax);
    return 0;
}

int cannula_volume(int fd, void *out) {
    struct statvfs v = {0};
    return read_volume(fd, &v, out);
}

// Compare the byte layout with named fields from exactly the same snapshot.
int cannula_volume_counts(int fd, void *out, uint64_t *unit, uint64_t *total, uint64_t *available) {
    struct statvfs v = {0};
    if (read_volume(fd, &v, out) < 0) return -1;
    *unit = v.f_frsize;
    *total = v.f_blocks;
    *available = v.f_bavail;
    return 0;
}

int cannula_poll(struct pollfd *items, size_t count, int timeout_ms) {
    // Linux accepts an unsigned int count even though nfds_t is wider.
    if (count > UINT32_MAX) {
        errno = EINVAL;
        return -1;
    }
    return poll(items, count, timeout_ms);
}

int cannula_pipe(int flags, int *reader, int *writer) {
    int ends[2];
    if (pipe2(ends, flags) < 0) return -1;
    *reader = ends[0];
    *writer = ends[1];
    return 0;
}

int cannula_available(int fd, int *count) {
    return ioctl(fd, FIONREAD, count);
}

int cannula_memory_file(void) {
    return memfd_create("cannula", MFD_CLOEXEC);
}

int cannula_stat(int fd, void *out) {
    struct stat s = {0};
    if (fstat(fd, &s) < 0) return -1;
    memcpy(out, &s, sizeof s);
    return 0;
}

// A synthetic record exercises the actual C field positions, including padding.
void cannula_sample(void *out) {
    struct stat s = { .st_ino = 41, .st_nlink = 3, .st_mode = S_IFREG | 0640,
        .st_uid = 77, .st_gid = 88, .st_rdev = 99, .st_size = INT64_C(4294967297),
        .st_blocks = 15, .st_atim = {-2, 7}, .st_mtim = {8, 9}, .st_ctim = {10, 11} };
    memcpy(out, &s, sizeof s);
}

int cannula_limit(int resource, void *out) {
    struct rlimit r;
    if (getrlimit(resource, &r) < 0) return -1;
    memcpy(out, &r, sizeof r);
    return 0;
}

int cannula_nofile_soft(uint64_t value) {
    struct rlimit files;
    if (getrlimit(RLIMIT_NOFILE, &files) < 0) return -1;
    if (value > files.rlim_max) {
        errno = EINVAL;
        return -1;
    }
    if (value == files.rlim_cur) return 0;
    files.rlim_cur = value;
    return setrlimit(RLIMIT_NOFILE, &files);
}

int cannula_clock(int id, void *out) {
    struct timespec t;
    if (clock_gettime(id, &t) < 0) return -1;
    memcpy(out, &t, sizeof t);
    return 0;
}

int cannula_pending(void *out) {
    sigset_t pending = {0};
    if (sigpending(&pending) < 0) return -1;
    memcpy(out, &pending, sizeof pending);
    return 0;
}

int cannula_disposition(int signum, int *flags) {
    struct sigaction action;
    if (sigaction(signum, NULL, &action) < 0) return -1;
    *flags = action.sa_flags;
    if (action.sa_handler == SIG_DFL) return 0;
    if (action.sa_handler == SIG_IGN) return 1;
    return 2;
}

int cannula_pid(void) { return getpid(); }
int cannula_ppid(void) { return getppid(); }
int cannula_pgrp(void) { return getpgrp(); }
unsigned cannula_uid(void) { return getuid(); }
unsigned cannula_euid(void) { return geteuid(); }
unsigned cannula_gid(void) { return getgid(); }
unsigned cannula_egid(void) { return getegid(); }

int cannula_range_lock(int fd, int operation, int64_t start, int64_t length) {
#ifdef F_OFD_SETLK
    struct flock request = {
        .l_whence = SEEK_SET,
        .l_start = start,
        .l_len = length,
        .l_pid = 0,
    };
    switch (operation) {
    case 0: request.l_type = F_RDLCK; break;
    case 1: request.l_type = F_WRLCK; break;
    case 2: request.l_type = F_UNLCK; break;
    default:
        errno = EINVAL;
        return -1;
    }
    return fcntl(fd, F_OFD_SETLK, &request);
#else
    (void)fd;
    (void)operation;
    (void)start;
    (void)length;
    errno = ENOSYS;
    return -1;
#endif
}
