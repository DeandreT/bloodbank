# cannula

Linux x86-64 LP64 bindings for Blood 0.0.23. Use linear `std.os.Fd` owners for
files, pipes and sockets. Calls that borrow a descriptor leave it open. Errors
carry the native number in `std.os.Errno.code`.

The package builds a small C11 bridge against Linux system headers. It requires
the GNU userspace ABI, including `memfd_create`. Grant the dependency
`allow_ffi: true` and declare `ffi: Ffi {}` in an application that provides
`std.os.Libc`. Provide `cannula.Native` for pipe creation, descriptor metadata,
pending signals, process identity, limits, clocks and anonymous files.

## Wait for a pipe

```blood
pub fn main() fails { std.os.Errno } {
    provide { cannula.Native, std.os.Libc } {
        let (reader, writer) = cannula.pipe2(cannula.O_CLOEXEC | cannula.O_NONBLOCK)?
        defer std.os.close_quiet(move reader)
        defer std.os.close_quiet(move writer)
        let sent = cannula.write(writer, "tick")?
        let events = cannula.poll(reader, cannula.POLLIN, 0)?
        if (events & cannula.POLLIN) != 0 {
            let count = cannula.available(reader)?
            std.os.print("sent $sent; queued $count\n")?
        }
    }
}
```

`pipe2` applies the requested flags atomically. `open`, `socket`, `socket_pair`,
`duplicate` and `memory_file` always select close-on-exec. `descriptor_flags`
and `set_cloexec` apply to one descriptor. `status_flags` and `set_nonblocking`
operate on the shared open file description. Serialize concurrent flag changes.

`poll` returns all reported bits, including hangup and error. Zero means
timeout; a negative timeout waits indefinitely. `poll_many` accepts a
`std.os.PollBatch` and a count up to 16. Keep the referenced owners open.
`read` and `write` issue one call each; handle short counts and `EINTR`.
An empty nonblocking pipe with a live writer gives `EAGAIN`. A read with a
nonempty buffer returns zero once all writers close and queued data drains.
Writes to a closed pipe can raise `SIGPIPE`. For sockets use `std.os.send`
to suppress that signal, `std.os.recv` to read and `shutdown` to finish one
direction. `socket_pair(true)` creates two nonblocking local stream endpoints.

## Inspect a process

```blood
pub fn inspect() -> (i32, u64, i64) needs { cannula.Native } fails { std.os.Errno } {
    let who = cannula.identity()?
    let files = cannula.getrlimit(cannula.RLIMIT_NOFILE)?
    let now = cannula.clock_gettime(cannula.CLOCK_MONOTONIC)?
    (who.pid, files.rlim_cur, now.tv_sec)
}
```

`RLIM_INFINITY` is the unsigned maximum. `signal_action` reports the disposition
and flags without installing a handler. `sigpending` takes a snapshot.
`SigSet` edits affect local storage only, with bit numbers 1 through 64.
The wrappers are for ordinary execution outside signal handlers.

## Inspect and map a file

```blood
pub fn first_byte(path: str) -> Option<u8> needs { cannula.Native, std.os.Libc } fails { std.os.Errno } {
    let fd = cannula.open(path, cannula.O_RDONLY | cannula.O_NOFOLLOW, 0)?
    defer std.os.close_quiet(move fd)
    let s = cannula.fstat(fd)?
    if s.file_type() != cannula.S_IFREG || s.st_size == 0 { return .None }
    let m = cannula.map_read(fd, 0, 1)?
    let value = m.byte(0)
    m.close()?
    value
}
```

Use `metadata(path_bytes, follow)` for byte paths and symlink control. It opens
an `O_PATH` descriptor, so descriptor exhaustion can fail the lookup.
`map_read` requires a stable regular file, a 4096-byte aligned offset and a
nonempty range within the file. Truncating a mapped file can cause `SIGBUS`.
Close each mapping once and discard its views before closing.

## ABI and scope

`int` and process IDs use `i32`; user IDs, group IDs and mode bits use `u32`.
`long`, `ssize_t`, `time_t` and `off_t` use `i64`; `size_t`, device numbers,
inode numbers, link counts and resource limits use `u64`. The C bridge checks
sizes, alignments, selected field offsets and flag values against the headers.
Blood exposes `Stat`, `Timespec`, `Rlimit`, `SigSet` and uses `std.os.PollFd`
and `std.os.LinuxSigaction` for the corresponding native layouts.

Linux builds with another architecture or data model are rejected by the
bridge. The constants describe this target only. The API limits variadic
operations to specific argument shapes and omits arbitrary device requests,
signal installation, limit changes and writable raw mappings.

Run `blood test --engine native` on the supported target. The fixtures use
anonymous descriptors and local socket pairs, with no external network peer.
