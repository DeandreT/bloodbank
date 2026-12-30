# intima

Unix file, socket and process operations for Blood 0.0.27. The library uses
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

`open` and `directory` accept OS paths. `open_at`, `directory_at`, and
entry mutations accept **one entry** as bytes, including non-UTF-8 names.
Empty names, dot components, slashes and embedded zero bytes fail with
`EINVAL`. `names` reads raw entries through a fresh cursor in
filesystem order, skipping `.` and `..`. Results can change during enumeration.

`Open {}` reads an existing object, sets close-on-exec and refuses to follow
the final symlink. Set `follow: .Yes` only when resolving the target is
intended. Initial paths use normal OS resolution, including intermediate links
and trailing slashes. Choose the starting directory yourself; these calls
provide no sandbox. Use `nonblocking: true` when a FIFO could otherwise block.

## Walk a relative path and inspect capacity

```blood
pub fn available(root: std.os.DirFd) -> u64
    needs { std.os.Libc, intima.Unix } fails { std.os.Errno, std.Overflow } {
    let dir = intima.walk_at(root, "cache/shards", .No)?
    defer std.os.DirFd.close_quiet(move dir)
    let space = intima.capacity(dir.borrow())?
    space.bytes.available
}
```

`walk_at` opens each directory through the preceding handle. `open_path_at(root,
"cache/shards/index", .No, intima.Open {})` applies `.No` to the intermediate
directories and `Open.follow` to the leaf. These paths use raw bytes and require
nonempty components; absolute paths, doubled or trailing slashes, `.` and `..`
are rejected. Each step closes its previous temporary handle. Following a
symlink can leave the starting tree.

`capacity` borrows a file or directory and calls `fstatvfs`. `blocks`, `files`
and `bytes` each expose `total`, `free` and `available` to the caller. `unit`
uses the fragment size, falling back to `block_size` when the fragment size is
zero. A zero unit fails with `EINVAL`; byte products that cannot fit in `u64`
raise `std.Overflow`. Space can change between observations.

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

Use `intima.exchange_at(left, "draft", right, "current")?` to swap two
existing entries on the same filesystem in one `renameat2(RENAME_EXCHANGE)`.
Both names survive. Open handles still refer to their original objects.
A missing peer leaves the other entry untouched and returns `ENOENT`.
The same libc requirement applies, and the filesystem must support exchange.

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
- `let (reader, writer) = intima.pipe(.No)?` creates an anonymous Linux pipe.
  `pipe2` sets close-on-exec on both ends at creation. `.No` also sets both
  ends nonblocking; `.Yes` leaves them blocking. Close each owner once.
  An empty nonblocking pipe returns `EAGAIN` while any writer remains,
  including a duplicate. After the last writer closes, drain buffered data
  before expecting a nonempty read request to return zero.
- `socket_pair(.No)` returns two nonblocking local stream endpoints. `connect`
  dials a TCP address with an optional relative `std.os.Timespec`. Use `send`
  and `receive` on sockets; ordinary writes to broken pipes can raise SIGPIPE.
- `poll(fd, .Read, 0)` probes immediately; `-1` waits indefinitely. A timeout
  returns `.None`. Readiness can include both buffered data and hangup.
  `wait_until` recomputes the remaining wait after interruptions against an
  absolute `std.sys.Clock.now()` deadline in nanoseconds. Use a progressing
  monotonic clock for future deadlines.

```blood
pub fn pending(a: std.os.Fd, b: std.os.Fd, deadline: u64) -> Vec<intima.Event>
    needs { intima.Unix, std.sys.Clock } fails { std.os.Errno } {
    let watches: [intima.Watch; 2] = [
        intima.Watch { fd: a.borrow(), interest: .Read },
        intima.Watch { fd: b.borrow(), interest: .Read },
    ]
    intima.wait_set_until(watches, deadline)?
}
```

`poll_set(watches, timeout_ms)` makes one kernel call and propagates `EINTR`.
Zero probes once. Positive timeouts work even after the last watch is removed.
`-1` waits indefinitely with at least one watch; an indefinite empty wait or
any smaller timeout fails with `EINVAL`. An empty result means timeout. Each
event has its zero-based `index` and `ready` flags; duplicate watches keep
their own indices. OS descriptor limits still apply.

For a timer-only cycle, pass an empty watch list:

```blood
pub fn pause_until(deadline: u64) needs { intima.Unix, std.sys.Clock } fails { std.os.Errno } {
    let watches: Vec<intima.Watch> = []
    let _ = intima.wait_set_until(watches, deadline)?
}
```

`wait_set_until` uses an absolute monotonic nanosecond deadline. After `EINTR`
it subtracts elapsed time and rounds the remaining wait up to milliseconds.
An expired deadline gets one zero-time probe. If that probe is interrupted,
`EINTR` reaches the caller. Other errors propagate immediately.

## Gather writes and scatter reads

For a header and payload that already live in separate buffers, pass their
borrowed slices directly to `writev`. To fill a split receive buffer, pass
`readv` the storage and a list of half-open ranges in transfer order:

```blood
pub fn send_record(fd: std.os.BorrowedFd, header: [u8], payload: [u8]) -> u64
    needs { intima.Unix } fails { std.os.Errno } {
    intima.writev(fd, [header, payload])?
}

pub fn receive_wrap(fd: std.os.BorrowedFd, mut ring: [u8]) -> u64
    needs { std.os.Libc } fails { std.os.Errno } {
    let spans: [intima.ReadSpan; 2] = [
        intima.ReadSpan { start: 6, end: 8 },
        intima.ReadSpan { start: 0, end: 3 },
    ]
    intima.readv(fd, mut ring, spans)?
}
```

With an eight-byte buffer, a three-byte read fills positions 6, 7 and 0.
Both calls borrow the descriptor on Linux and macOS and retry only `EINTR`.
Advance by the returned count across entries, including a partial last entry.
`EAGAIN` leaves the request pending for the caller. An empty transfer returns
zero without I/O. With positive capacity, zero on a regular file or byte
stream means EOF. As with `write`, a broken pipe can raise SIGPIPE.

Both calls accept up to `MAX_VECTORS` (16) entries including empty ones.
Supply `intima.Unix` for `writev`. It lends each slice to one native
gather operation without copying payloads or retaining pointers.
`readv` uses `std.os.Libc` and supports up to
`MAX_SCATTER_BYTES` (64 KiB) in total. It reads a single span directly;
for multiple spans it reads once into a buffer of the requested size and
copies only the received prefix. Too many entries, reversed, overlapping
or out-of-bounds read ranges, and excessive lengths fail with `EINVAL`
before I/O. Empty ranges may coincide with other ranges.

## Native access

Target 64-bit Linux or macOS with a C11 compiler and system headers. The
package builds `native.c` for capacity, poll sets, gather writes and Linux affinity.
`walk_at`, `open_path_at`, `capacity`, poll sets, `duplicate`, `identity`, `limits`, `thread_id`
and `yield_now` fail with `ENOSYS` outside these operating systems. `fifo_at`,
`affinity`, `rename_noreplace_at`, `exchange_at` and `pipe` fail with `ENOSYS`
outside Linux.

Use this standalone `package.blood` for the `inspect` example:

```blood
Package {
    name: "example"
    toolchain: "0.0.27"
    src: "."
    caps: [.Clock, .Random]
    ffi: Ffi {}
    deps: [
        Dep {
            name: "intima"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be"
                path: "libraries/intima"
            }
            caps: [.Clock, .Random]
            allow_ffi: true
        }
    ]
}
```

Keep both capabilities for descriptor-only use. Leave out Intima’s `test_caps`.
The application declares `ffi: Ffi {}` because it provides `std.os.Libc`
for descriptor operations. `allow_ffi` authorizes Intima’s native code.
Supply `intima.Unix` for `identity`,
`limits`, `thread_id`, `yield_now`, `fifo_at`, `rename_noreplace_at`,
`exchange_at`, `pipe`, `capacity`, `affinity`, `writev` and poll sets.

```blood
pub fn descriptor_budget() -> intima.Limits needs { intima.Unix } fails { std.os.Errno } {
    intima.limits(.Descriptors)?
}
```

Limits are read-only; `.None` means infinity. `thread_id` identifies a live
pthread within its process and is distinct from a kernel thread ID.
`affinity()` returns the calling thread's permitted CPU indices in ascending
order. A kernel mask larger than 1,048,576 bits yields `EINVAL`.

`child_status(mut child, timeout_ns)` observes only a caller-owned
`std.sys.IoChild`. It drains captured output while waiting, leaves stdin open
and returns `.Some` with a cached `std.sys.Exit` (`.Code`, `.Signal` or
`.Unknown`). `.None` means timeout or cancellation. Command budget failures
propagate as `std.sys.IoError`. The caller must still consume the handle with
`std.sys.IoChild.close_exit(move child)` or another standard finalizer.

`random_fill` takes `std.sys.Random`; provide
`std.sys.Random.Live` for OS entropy. Discard the buffer on failure.

Run `blood test --engine native` for the filesystem and socket fixtures.
Tests use private temporary directories and local socket pairs. The test-only
`.Process` grant lets one fixture spawn `/bin/sh -c 'exit 7'` in a private
directory with an empty environment and null streams. No external network
service or changes to process limits are required.

## Retry a competing publication on Linux

The [publication test](examples/publication/move_tests.blood) keeps a file open
across a collision and a retry to the same name. From `libraries/intima/`,
run it as a separate package with Blood 0.0.27. The temporary workspace
owns the toolchain pin and uses a copy of the library.

```sh
(
set -e
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/intima"
cp fs.blood io.blood unix.blood vector.blood native.c "$work/intima/"
sed '/^[[:space:]]*toolchain:/d' package.blood > "$work/intima/package.blood"
cp -R examples/publication "$work/publication"
echo 'Workspace { toolchain: "0.0.27", members: ["intima", "publication"] }' > "$work/workspace.blood"
cd "$work"
blood pkg lock
blood test --engine native publication/move_tests.blood
)
```
