# cannula

Linux x86-64 LP64 bindings for Blood 0.0.26. Use linear `std.os.Fd` owners for
files, pipes and sockets. Calls that borrow a descriptor leave it open. Native
errors carry the number in `std.os.Errno.code`. Child waits use `std.sys.IoError`.

The package builds a small C11 bridge against Linux system headers. It requires
the GNU userspace ABI, including `memfd_create`. Provide `cannula.Native`
for pipe creation, descriptor metadata, volume statistics, variable-length
polling, pending signals, process identity, limits, clocks and anonymous files.

## Wait for a pipe

Save this as `package.blood`:

```blood
Package {
    name: "pipe_example"
    toolchain: "0.0.26"
    src: "."
    entry: "pipe_example.main"
    caps: [.Process]
    ffi: Ffi {}
    deps: [
        Dep {
            name: "cannula"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be"
                path: "libraries/cannula"
            }
            caps: [.Process]
            allow_ffi: true
        }
    ]
}
```

The compiler checks the downloaded package's child operations, which use
`std.sys.Process`. Allow `.Process` in the app and grant it to Cannula even
when you only use pipes. `allow_ffi` permits Cannula's C bridge. The app
declares `ffi: Ffi {}` to provide `std.os.Libc`. At runtime this example
provides only `cannula.Native` and `std.os.Libc`.

Save this as `main.blood` beside `package.blood`:

```blood
namespace pipe_example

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

### Poll a variable number of entries

```blood
pub fn ready(mut entries: Vec<std.os.PollFd>) -> i32 needs { cannula.Native } fails { std.os.Errno } {
    let count = entries.len()
    cannula.poll_range(mut entries, 0, count, 0)?
}
```

`poll_range` takes a start index, count and timeout in milliseconds. It rejects
out-of-bounds ranges with `EINVAL` before touching any entry. With an existing
mutable slice use `poll_slice(mut entries, timeout_ms)` directly. Both submit
the selected entries in one call. On success inspect each `revents`; the return
value counts entries with events, including duplicates. A negative descriptor
is ignored. Keep every referenced descriptor open throughout the call. Linux
can reject a count above `RLIMIT_NOFILE`. An empty range still honors the timeout.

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

### Set a descriptor budget

`set_nofile_soft` changes the calling process's soft `RLIMIT_NOFILE` for
all its threads. Use it during single-threaded startup with exclusive control
of the limit. Reading and updating the pair take separate system calls.
The bridge carries the current hard limit forward and rejects a request
above it with `EINVAL`. Other system errors propagate as `std.os.Errno`.

```blood
pub fn cap_descriptors() needs { cannula.Native } fails { std.os.Errno } {
    let files = cannula.getrlimit(cannula.RLIMIT_NOFILE)?
    if files.rlim_cur > 256 {
        cannula.set_nofile_soft(256)?
    }
}
```

Existing descriptors stay open. New allocations can fail with `EMFILE`.
Children inherit the limit. To restore it, save `rlim_cur` before changing it
and pass the saved value to `set_nofile_soft` while still in exclusive control.

## Collect an owned child

```blood
pub fn finish(move raw: std.sys.IoChild) -> cannula.WaitStatus
    needs { std.sys.Process } fails { std.sys.IoError }
{
    let child = cannula.Child.take(move raw)
    cannula.Child.close(move child)?
}
```

Pass a fresh `std.sys.spawn_io` handle from your own task. Provide
`std.sys.SystemProcess` at the application boundary with the `.Process`
capability. `Child.take` closes the input pipe. `child.try_wait()?` returns
`Pending` immediately if still running. `child.wait_within(ns)?` can also
return `Pending` on timeout or scope cancellation. It buffers captured output;
use null streams for status-only jobs with unbounded output. A nonblocking
probe alone cannot drain a full pipe.

The first completed wait reports `Exited(code)`, `Signaled(number)` or
`Unknown`. Later probes report `Reaped`. Always consume the handle: `close`
discards output, while `collect` returns text from both captured streams.
Both return any unreported status, or `Reaped` after an earlier report.

```blood
pub fn diagnostics(cmd: std.sys.Command) -> cannula.ChildOutput
    needs { std.sys.Process } fails { std.sys.IoError }
{
    let options = std.sys.SpawnOptions {
        stdin: .Null, stdout: .Capture, stderr: .Capture,
        own_group: true, reset_sigpipe: false,
    }
    let raw = std.sys.spawn_io(cmd, options)?
    let child = cannula.Child.take(move raw)
    cannula.Child.collect(move child)?
}
```

Read `output.status`, `output.stdout` and `output.stderr` even on a nonzero
exit. Collection drains both streams together and includes bytes buffered by
`wait_within`. It preserves each stream's order; it cannot reconstruct the
order between streams. Invalid UTF-8 becomes replacement characters.
Blood 0.0.26 caps each captured stream at `std.sys.MAX_CAPTURE_BYTES`
(128 MiB of raw data). Exceeding the limit fails with an I/O error. Decoded
strings and temporary buffers can require additional memory.

Set `cmd.timeout_ns` before spawning to bound the whole command. Exceeding
that budget during collection raises `IoKind.TimedOut`. A short probe that
returns `Pending` cannot distinguish cancellation from an unfinished wait.
Probe errors leave the handle owned; use `Child.abort(move child)` for
failure cleanup. Aborting can terminate the owned process group. All
consuming operations handle their own cleanup on error. No operation accepts
a PID.

### Collect binary output

```blood
pub fn read_payload(move raw: std.sys.IoChild) -> cannula.BinaryOutput
    needs { std.sys.Process } fails { std.sys.IoError, cannula.CaptureLimit }
{
    let child = cannula.Child.take(move raw)
    cannula.Child.collect_bytes(move child, 1048576)?
}
```

Spawn with `stdout: .Capture` and `stderr: .Capture` for separate `Vec<u8>`
values. `collect_bytes` retains NULs and invalid UTF-8, including data buffered
by `wait_within`. A stream redirected elsewhere yields an empty vector.
The result's `status` is `Reaped` if a probe already returned the exit.

The argument limits each returned stream independently, up to
`std.sys.MAX_CAPTURE_BYTES`. Zero accepts empty output. An oversized read
fails with `CaptureLimit { stream, limit }` and discards the partial result.
The provider may buffer up to 128 MiB on a sibling stream before the caller's
limit is checked. Provider failures, including its own capture ceiling, remain
`std.sys.IoError`. The return limit does not bound peak memory.

Use a finite command timeout: collection reads through EOF, which can be
delayed by a descendant holding a pipe open. A read failure aborts the owned
child. The handle is consumed on success and failure.

## Coordinate file updates

`set_range_lock` borrows an open file description through `fd.borrow()`.
Use `.Shared` on a readable file, `.Exclusive` on a writable file, and
`.Unlock` to release the selected bytes. All three operations need `Native`.

```blood
pub fn write_header(path: str) needs { cannula.Native, std.os.Libc } fails { std.os.Errno } {
    let fd = cannula.open(path, cannula.O_RDWR | cannula.O_NOFOLLOW, 0)?
    defer std.os.close_quiet(move fd)
    cannula.set_range_lock(fd.borrow(), .Exclusive, 0, 4)?
    std.os.write_all(fd, "DATA")?
    cannula.set_range_lock(fd.borrow(), .Unlock, 0, 4)?
}
```

The start is an absolute byte offset. A positive length selects exactly that
many bytes; zero extends through EOF and future growth. Negative arguments
fail with `EINVAL`, and an unrepresentable last byte fails with `EOVERFLOW`.
Locks are advisory. A conflicting independent open receives `EAGAIN` or
`EACCES` immediately. Duplicates share one lock owner: any duplicate can
change or unlock its ranges. Closing the last reference releases its locks.

The bridge uses Linux `F_OFD_SETLK` only. Missing header support returns
`ENOSYS`. Kernel and filesystem errors, including `EINVAL` for an unknown
command or `EOPNOTSUPP` for unsupported locking, propagate as `std.os.Errno`.
The package requires Linux x86-64 LP64.

## Read filesystem capacity

```blood
pub fn capacity(fd: std.os.Fd) -> (u64, u64) needs { cannula.Native } fails { std.os.Errno } {
    let v = cannula.fstatvfs(fd.borrow())?
    (v.total_bytes()?, v.available_bytes()?)
}
```

`StatVfs` contains the eleven standard unsigned 64-bit fields through
`f_namemax` (88 bytes). The bridge uses a full native record internally.
`f_bsize` gives the preferred transfer size; `f_frsize` is the byte unit for
`f_blocks`, `f_bfree` and `f_bavail`. `free_bytes()` includes reserved blocks,
while `available_bytes()` uses the unprivileged count. All three byte helpers
fail with `EINVAL` for a zero unit or `EOVERFLOW` for a product beyond `u64`.
Free space can change between queries.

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
signal installation, hard limit changes and writable raw mappings.

Run `blood test --engine native` on the supported target. Fixtures use a
private temporary directory, anonymous descriptors, local socket pairs and
short-lived `/bin/sh` children with empty environments and null input.
The output fixtures capture both streams and use `/bin/sleep` for the
command deadline case.
