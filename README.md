# cannula

Linux x86-64 LP64 bindings for Blood 0.0.23. Use linear `std.os.Fd` owners for
files, pipes and sockets. Calls that borrow a descriptor leave it open. Native
errors carry the number in `std.os.Errno.code`. Child waits use `std.sys.IoError`.

The package builds a small C11 bridge against Linux system headers. It requires
the GNU userspace ABI, including `memfd_create`. Grant the dependency
`allow_ffi: true` and declare `ffi: Ffi {}` in an application that provides
`std.os.Libc`. Provide `cannula.Native` for pipe creation, descriptor metadata,
volume statistics, variable-length polling, pending signals, process identity,
limits, clocks and anonymous files.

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
Blood 0.0.23 caps each captured stream at `std.sys.MAX_CAPTURE_BYTES`
(128 MiB of raw data). Exceeding the limit fails with an I/O error. Decoded
strings and temporary buffers can require additional memory.

Set `cmd.timeout_ns` before spawning to bound the whole command. Exceeding
that budget during collection raises `IoKind.TimedOut`. A short probe that
returns `Pending` cannot distinguish cancellation from an unfinished wait.
Probe errors leave the handle owned; use `Child.abort(move child)` for
failure cleanup. Aborting can terminate the owned process group. Both
consuming operations handle their own cleanup on error. No operation accepts
a PID.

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
signal installation, limit changes and writable raw mappings.

Run `blood test --engine native` on the supported target. Fixtures use a
private temporary directory, anonymous descriptors, local socket pairs and
short-lived `/bin/sh` children with empty environments and null input.
The output fixtures capture both streams and use `/bin/sleep` for the
command deadline case.
