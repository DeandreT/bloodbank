# intima

Unix file, socket and process operations for Blood 0.0.23. The library uses
`std.os.Fd` and `std.os.DirFd` as linear owners. A borrowed descriptor stays
valid for the lifetime of its owner. Kernel failures carry `std.os.Errno`;
inspect `e.code`, `e.name()` or `e.message()`.

## Inspect a file relative to a directory

```blood
namespace example

pub fn inspect(root: str, leaf: str) -> intima.Metadata
    needs { std.os.Libc } fails { std.os.Errno } {
    let dir = intima.directory(root, .No)?
    defer std.os.DirFd.close_quiet(move dir)
    let file = intima.open_at(dir, leaf, intima.Open { nonblocking: true })?
    intima.with_fd<intima.Metadata>(move file) { fd =>
        try intima.metadata(fd)
    }?
}
```

`inspect("samples", "marker")` reads the opened object's type, length, mode,
identity, ownership, link count and timestamps. Compare `info.kind is .Regular`
before interpreting `info.len` as a file length. `metadata_at` queries the
directory entry directly and can inspect a symbolic link with `.No`.

`open` and `directory` accept OS paths. Relative operations accept **one
entry** as bytes, including non-UTF-8 names. Empty names, dot components,
slashes and embedded zero bytes fail with `EINVAL`. Use `directory_at` for
each nested component. `names` reads raw entries through a fresh cursor in
filesystem order, skipping `.` and `..`. Results can change during enumeration.

`Open {}` reads an existing object, sets close-on-exec and refuses to follow
the final symlink. Set `follow: .Yes` only when resolving the target is
intended. Initial paths use normal OS resolution, including intermediate links
and trailing slashes. Choose the starting directory yourself; these calls
provide no sandbox. Use `nonblocking: true` when a FIFO could otherwise block.

## Create and release a file

```blood
pub fn store(dir: std.os.DirFd, bytes: [u8]) needs { std.os.Libc } fails { std.os.Errno } {
    let options = intima.Open { access: .Write, creation: .Exclusive }
    let fd = intima.open_at(dir, "marker", options)?
    intima.with_fd<()>(move fd) { out =>
        try intima.write_all(out, bytes)
    }?
}
```

`.Exclusive` fails if the entry exists. `.Create` opens or creates it. The
default creation mode is `0600` (decimal 384), filtered by the process umask.
`truncate` and `append` require write access. `directory: true` requires
read-only access and `.Existing`. `mkdir_at`, `rename_at` and `unlink_at`
operate on directory handles; `rename_at` may replace a destination.

For create-only moves, `intima.rename_noreplace_at(staging, "draft", output, "final")?`
asks Linux to move the entry atomically with `renameat2(RENAME_NOREPLACE)`.
An existing entry, including a dangling symlink, causes `EEXIST` and leaves
both names intact. This call requires libc with `renameat2` (glibc 2.28 or
later) and a filesystem supporting the flag. Kernel and filesystem errors
propagate directly; there is no fallback to a replacing rename.

`with_fd` consumes the owner and closes once on success or typed failure. A
body error takes precedence over a closing error. Traps bypass structured
cleanup. For direct ownership use `close(move fd)` or arrange a quiet deferred
close. Never retry close. `duplicate` creates a second close-on-exec owner
sharing the offset and file status flags.

## I/O and readiness

- `read`, `write`, `read_at` and `write_at` can return short counts.
  Positioned operations preserve the cursor. `write_all` can leave a prefix
  written on failure. Use `seek` with `.Start`, `.Current` or `.End`.
- `retry() { try operation() }?` repeats only `EINTR`. Use it when restarting
  is safe. Nonblocking callers must handle `EAGAIN`.
- `socket_pair(.No)` returns two nonblocking local stream endpoints. `connect`
  dials a TCP address with an optional relative `std.os.Timespec`. Use `send`
  and `receive` on sockets; ordinary writes to broken pipes can raise SIGPIPE.
- `poll(fd, .Read, 0)` probes immediately; `-1` waits indefinitely. A timeout
  returns `.None`. Readiness can include both buffered data and hangup.
  `wait_until` recomputes the remaining wait after interruptions against an
  absolute `std.sys.Clock.now()` deadline in nanoseconds. Use a progressing
  monotonic clock for future deadlines.

## Native access

Target 64-bit Linux or macOS. `duplicate`, `identity`, `limits`, `thread_id`
and `yield_now` fail with `ENOSYS` outside these operating systems. `fifo_at`
and `rename_noreplace_at` fail with `ENOSYS` outside Linux.
Supply `std.os.Libc` at the application
boundary for descriptor operations. Supply `intima.Unix` for `identity`,
`limits`, `thread_id`, `yield_now`, `fifo_at` and `rename_noreplace_at`. An application using native
bindings needs `ffi: Ffi {}` and must grant `allow_ffi: true` to the dependency.
Grant `.Clock` and `.Random` for the corresponding services.

```blood
pub fn descriptor_budget() -> intima.Limits needs { intima.Unix } fails { std.os.Errno } {
    intima.limits(.Descriptors)?
}
```

Limits are read-only; `.None` means infinity. `thread_id` identifies a live
pthread within its process. `random_fill` takes `std.sys.Random`; provide
`std.sys.Random.Live` for OS entropy. Discard the buffer on failure.

Run `blood test --engine native` for the filesystem and socket fixtures.
Tests use private temporary directories and local socket pairs; they require
no external network service or changes to process limits.
