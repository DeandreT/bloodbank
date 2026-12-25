# Aliquot

Aliquot builds binary records and reads fields from one or two contiguous regions.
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

See `storage_tests.blood` and `cursor_tests.blood` for boundary cases.

MIT licensed.
