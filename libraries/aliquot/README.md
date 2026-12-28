# Aliquot

Aliquot builds binary records and reads fields from contiguous or segmented input.
It uses Blood 0.0.23, the standard library, and no host capabilities.

## Build a record

```blood
namespace sample

pub fn label() -> aliquot.Frozen fails { aliquot.Error } {
    let out = aliquot.Buffer.with_capacity(12)
    out.put_u16(0x0102, .Big)?
    out.put_slice("hazel")?
    out.freeze()
}
```

`Buffer.new()` starts empty. `zeroed(n)` starts with `n` initialized octets.
`copy_from(src)` copies a slice, and `from_vec(move data)` takes ownership.
`freeze()` consumes a `Buffer`. `thaw()` consumes a `Frozen` and returns an
unlimited writer. Both owners support `into_vec()` to extract the unread data.

## Read a field across a boundary

```blood
namespace sample

pub fn payload(left: [u8], right: [u8]) -> aliquot.Frozen fails { aliquot.Error } {
    let input = aliquot.Cursor.chain(left, right)
    let size = input.get_u16(.Big)?
    input.copy_to_frozen(size.to_u64())?
}
```

`Cursor.new(src)`, `packet.cursor()` and `Cursor.chain(left, right)` copy the
input into an owned snapshot. The original can change or go out of scope.
`Cursor.from_vec(move data)` takes ownership of an existing vector.
`input.clone()` duplicates the full snapshot and its position. `take(n)`
copies only the next `n` octets or the remaining input, whichever is shorter.
The new cursor advances independently and reports positions relative to the
original snapshot, even for nested windows. `chunk()` and `second_chunk()`
borrow the two visible runs in order and preserve the original split point.
Finish using these slices before advancing. Use `next()` on a local cursor to advance its
position. It returns `.None` each time after the end. This example sums up
to three octets without advancing the source:

```blood
namespace sample

pub fn prefix_sum(input: aliquot.Cursor) -> u64 {
    let window = input.take(3)
    let sum: u64 = 0
    while true {
        let .Some(item) = window.next() else { break }
        sum += item.to_u64()
    }
    sum
}
```

`get_u8` and `get_i8` read one octet. The `get_u16`, `get_i16`, `get_u32`,
`get_i32`, `get_u64`, `get_i64`, `get_f32`, `get_f64` and `get_word128`
methods take `.Big`, `.Little` or `.Native`. Native order is little-endian on
the supported targets. `Word128` holds `high` and `low` 64-bit words, including
signed two's complement bit patterns. The matching `put_` methods take the
value first. `put_uint(value, width, order)` and `put_int` emit the low `width`
octets. `get_uint(width, order)` and `get_int` read them with zero or sign
extension. Widths run from zero through eight; an empty field decodes to zero.

## Handle partial input

```blood
namespace sample

pub fn inspect(src: [u8]) -> Option<u32> {
    let input = aliquot.Cursor.new(src)
    let field = try input.get_u32(.Little)
    field.ok()
}
```

Use `?` to propagate a typed failure or `try` to inspect a `Result`.
`Short` and `Full` carry `requested` and `available`. `InvalidRange` rejects
invalid endpoints and `InvalidWidth` rejects oversized integer fields.
A failed exact operation preserves positions and content. This guarantee
applies per call: a successful header read stays consumed if a later read fails.
`copy_to_slice(mut dst)` fills the entire destination. `read(mut dst)` fills
as much as possible and returns the count, including zero at end of input.

## Ownership and bounds

- `view_of()` and `Frozen.view_range(start, end)` borrow storage. Only
  `Buffer.slice_mut(start, end)` grants exclusive editing of initialized data.
  Ranges are half-open and relative to the first unread octet.
- `Frozen.slice(start, end)` copies a retained range that survives its parent.
  `advance(n)` moves an owner's start, and `truncate(n)` shortens its end.
  `clear()` empties it. Cursor reads leave the owner's start unchanged.
- `split_to(n)` returns a prefix; `split_off(at)` returns a suffix. Splits
  allocate independent storage. On a `Buffer`, `at` can extend into spare
  capacity, producing an empty tail with reserved space. The original allocation
  keeps its spare space. `split()` extracts all content, and `unsplit(mut tail)`
  appends the donor's contents and clears it on success.
- `try_reclaim(n)` checks whether the existing allocation can accommodate `n`
  more octets, compacting a consumed prefix if needed. `reserve(n)` can grow
  the allocation. Size checks protect arithmetic; allocation failure follows
  the standard library's behavior.
- `limit(n)` replaces the remaining append budget. `remaining_mut()` reports
  available writes. Truncation and clearing do not replenish the budget.
  A split leaves the budget on the original writer. `put(mut input)` drains a
  cursor after checking the whole length. `put_chain(mut a, mut b, src)` fills
  `a` up to its budget and sends the remainder to `b`.
- `put_bytes(value, count)` repeats one octet. `resize(n, fill)` initializes
  newly visible content. `extend_from_within(start, end)` appends an internal
  range. `write_spare(n, callback)` supplies a zeroed mutable slice; the callback
  returns the prefix length to keep. Overreporting commits nothing.

## Share an immutable allocation

`Frozen.retain()` transfers the vector into a linear `Retained` handle.
It compacts any already-consumed prefix. `Retained.from_vec(move data)` takes
a vector directly. Both create a standard atomic shared owner. `slice`,
`split_to` and `split_off` create another handle with its own bounds over
the same vector. An invalid range returns `.None` and leaves the source
unchanged. Even an empty successful range holds one reference.

```blood
namespace sample

pub fn has_tag(move packet: aliquot.Frozen) -> bool {
    let root = packet.retain()
    let .Some(tag) = root.slice(0, 3) else {
        aliquot.Retained.release(move root)
        return false
    }
    aliquot.Retained.release(move root)
    let ok = tag.inspect({ src => std.bytes.eq(src, "map") })
    aliquot.Retained.release(move tag)
    ok
}
```

`inspect` takes a `[u8] -> bool` predicate and returns its boolean result.
The predicate borrows just the selected range during the call. You can inspect
the same handle repeatedly without copying its contents or changing the owner
count. For other results, compute them inside the predicate and store owned
values in a captured local. Consume each handle
once with `Retained.release(move handle)` or `Retained.try_thaw(move handle)`.
`owners()` reads the current strong count. Only the atomic unwrap decides
whether thaw succeeds. `.Err(held)` gives the live handle back for later use
or release. `.Ok(writer)` contains only the selected range; a nonzero start
requires shifting that range to the front. No mutable view exists while a
second owner remains.

### Copy a range after releasing its parent

`Retained.copy_to_slice` requires an exact fit. For example, copying `[1, 3)`
from `bcde` writes `cd` into a two-byte destination. A smaller destination
returns `Full`; a larger one returns `Short`. Both errors leave every byte
untouched. The child keeps the allocation alive until the copy finishes.

<!-- retained-copy -->
```blood
namespace aliquot.buffered

priv fn copy_range(
    move packet: aliquot.Frozen, start: u64, end: u64, mut dst: [u8]
) fails { aliquot.Error } {
    let parent = packet.retain()
    let .Some(part) = parent.slice(start, end) else {
        aliquot.Retained.release(move parent)
        fail .InvalidRange
    }
    aliquot.Retained.release(move parent)
    let result = try part.copy_to_slice(mut dst)
    aliquot.Retained.release(move part)
    result?
}
```

From `libraries/aliquot`, run `sh examples/buffered/run.sh` with Blood 0.0.23.
The script builds a temporary workspace and compiles this exact snippet into
the [example](examples/buffered/main.blood) and its [tests](examples/buffered/main_tests.blood).
The executable exits silently on success.

The first reader peeks at `ab` twice, rejects a three-byte consume, then
consumes `a` and reads `bcd` across the split. The second reader limits its
read to the visible `b` with `with_read_limit`. An exact `put` of `cde`
fails without spending the two-byte budget or advancing the cursor. `pull`
then saves `cd` and leaves `e` unread. The next pull returns zero because
the writer is full, even though the cursor still has data.

## Partition writable capacity

```blood
namespace sample

pub fn record() -> aliquot.Buffer fails { aliquot.Error } {
    let b = aliquot.Buffer.with_capacity(16)
    let parts = b.partition(4)?
    parts.put(.Right, "river")?
    parts.put(.Left, "0005")?
    parts.reunite()
}
```

On success `partition(at)` leaves a fresh empty writer in `b`. One `Partition`
owns both ranges, with capacities `at` and `old_capacity - at`. The split uses
the unread start, and both sides spend the same append budget. `put` rejects
overflow. `view_of(side)` and `edit(side, start, end)` show only initialized
content. Finish an exclusive edit before accessing either side again.
Writing past an unfilled left side initializes an invisible gap. `reunite()`
transfers adjacent content directly; a remaining gap requires an in-place
shift of the right content. Explicit cloning duplicates initialized data and
retains logical limits; a clone may need to allocate on append.

## Borrow a sequence of runs

```blood
namespace sample

pub fn forward(parts: [Vec<u8>], mut at: u64, mut out: aliquot.Buffer) -> u64 fails { aliquot.Error } {
    let input = aliquot.Runs.new(parts)?
    let window = input.window(at, 4096)?
    window.pump(mut at, { src => try out.write(src) })?
}
```

`Runs` borrows the vector list and its contents. Keep them stable for the
view's lifetime. The caller owns `at`, an absolute offset shared by the full
input and any limited windows. Each operation scans from the first run to
locate the offset. `vectors(at, max_runs, visit)` visits up to `max_runs`
nonempty slices in order and returns the run count. It leaves `at` unchanged.
Call `advance(mut at, n)` after a consumer accepts `n` octets.

`read`, `copy_to_slice` and `get_uint` advance the supplied offset across
empty and partial runs. `pump` passes each slice to a callback returning
`Result<u64, aliquot.Error>`. It stops on a short write. An error or an
overreported length leaves earlier runs committed and the current run
unconsumed. Callback side effects belong to the caller. `Buffer.write`
accepts the prefix that fits its remaining budget.

### Keep a sink's error

Use `Runs.try_pump` or `Reader.try_send_with` when the callback returns
`Result<u64, E>`. Both return `Result<u64, aliquot.SendError<E>>`.
`.Sink(e)` carries the original error. `.InvalidRange` means the callback
reported more bytes than offered or the offset was outside the window.

```blood
priv enum QueueError { WouldBlock(str) }

test "resume after the queue becomes writable" {
    let parts: Vec<Vec<u8>> = [[97], [], [98]]
    let runs = aliquot.Runs.new(parts)?
    let at: u64 = 0
    let queue: Vec<u8> = []
    let first = runs.try_pump<QueueError>(mut at, { src =>
        if queue.len() == 1 { .Err(.WouldBlock("outbox")) } else {
            queue.push_bytes(src)
            .Ok(src.len())
        }
    })
    assert first is .Err(.Sink(.WouldBlock("outbox"))) && at == 1
    // Once there is space, offer only the unread suffix.
    assert runs.try_pump<QueueError>(mut at, { src =>
        queue.push_bytes(src)
        .Ok(src.len())
    }) is .Ok(1)
    assert std.bytes.eq(queue, "ab")
}
```

Return an error only if the sink accepted none of the offered run. For a
partial write, return the accepted count. A short count, including zero,
ends the call successfully. The count covers this call only. Earlier runs
stay committed even on error; retry with the same reader or offset.

## Binary fields

`Frozen.serialize` supplies raw octets to a fallible encoder. For example,
`payload.serialize({ src => out.put_field(src)? })?` writes a big-endian
eight-octet length and the payload to a `Buffer`. `Cursor.get_field()`
returns a `Frozen` and leaves the position unchanged on a short header or
body. Empty and non-UTF-8 fields need no text conversion.

## Read and write within a frame

`with_read_limit` and `with_put_limit` lend a restricted reader or writer
to a callback. The parent resumes at the first unconsumed octet or after
the last accepted append. An unused allowance expires when the callback
ends. A failed exact operation makes no progress; earlier successes stay
committed even if the callback propagates an error.

```blood
namespace sample

pub fn relay(mut input: aliquot.Cursor, mut out: aliquot.Buffer) fails { aliquot.Error } {
    let tag: u16 = 0
    input.with_read_limit(3, { mut frame =>
        tag = frame.get_u16(.Big)?
    })?
    out.with_put_limit(5, { mut packet =>
        packet.with_put_limit(2, { mut field =>
            field.put_u16(tag, .Big)?
        })?
        packet.put_slice("end")?
    })?
}
```

Nested scopes cannot enlarge the enclosing allowance. `read` and `write`
accept a fitting prefix and return its length. `copy_to_slice`, `put_slice`
and numeric operations are exact. Keep each linear handle in its callback.
Do not swap handles between active scopes. The API returns no borrowed
byte views. `Cursor.take` still creates an independent
snapshot. `Buffer.limit` still sets a replacement append budget on the parent.

## Transfer a byte stream

Move a cursor into a `Reader` and a buffer into a `Writer`. Each adapter
retains its position or budget between calls. Recover the owners with
`into_cursor()` and `into_buffer()`, including after a failed transfer.

```blood
namespace sample

pub fn prefix(mut input: aliquot.Reader) -> aliquot.Buffer fails { aliquot.Error } {
    let out = aliquot.Buffer.new()
    out.limit(5)
    let sink = out.into_writer()
    let _ = input.send_to(mut sink)?
    sink.into_buffer()
}
```

`Reader.read(mut dst)` fills across chunk boundaries, leaves the unused
tail of `dst` untouched and returns zero for an empty destination or EOF.
`Writer.write(src)` accepts the prefix that fits. A zero return with nonempty
input means the writer has no room. It does not discard the rest of the input.

`Reader.send_to` offers one contiguous run at a time to a `ByteSink`.
It advances only by the accepted count and stops on the first short write.
A sink must accept nothing on failure and report at most the offered length.
An error or invalid count leaves that run unread; earlier runs stay consumed.
The sink is responsible for its own side effects. `Buffer`, `Writer`,
`std.bytes.Bytes` and `std.bytes.Writer` implement `ByteSink`.

For a scoped destination, call `reader.send_with({ src => try field.write(src) })?`
inside `with_put_limit`. Each retry starts at the first unsent octet.
Keep the existing rule against swapping active handles.

`Writer.pull(mut source, max_bytes)` asks a `ByteSource` for one prefix of
at most 4096 octets, also capped by `max_bytes` and the remaining budget.
`Reader`, `Cursor` and `std.bytes.Reader` implement this input contract.
The source must initialize and report only the prefix it consumes. A full
writer or zero request leaves the source untouched. With room and a nonzero
request, a zero count means EOF. Overreporting fails with `InvalidRange`
and commits no bytes or budget. A custom source must manage its own state.
These adapters perform in-memory transfers.

Run `blood test stream_tests.blood --engine native` for the stream examples.

### Inspect a run before reading

`Cursor` and its owning `Reader` implement `BufferedSource`. `peek_chunk`
borrows the current run until its last use. `offset` reports the absolute
position. `consume` accepts zero even at EOF and rejects counts beyond the
current run with `Error.Short` without advancing. A `ByteSource` read can
continue across the boundary.

```blood
namespace sample

pub fn read_tagged<S: aliquot.BufferedSource + aliquot.ByteSource>(
    mut input: S, tag: u8, mut dst: [u8]
) -> Option<u64> fails { aliquot.Error } {
    let run = aliquot.BufferedSource.peek_chunk(input)
    if run.len() == 0 || run[0] != tag { return .None }
    aliquot.BufferedSource.consume(mut input, 1)?
    .Some(aliquot.ByteSource.read_some(mut input, mut dst))
}
```

Move a cursor into `into_reader()` to transfer ownership and recover it
with `into_cursor()` after the last read. Neither operation resets its offset.

MIT licensed.
