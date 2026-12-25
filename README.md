# antigen

Blood 0.0.23 library for 128-bit identifiers following [RFC 9562](https://www.rfc-editor.org/rfc/rfc9562). `Id` is a copyable, ordered, hashable pair of unsigned words. The high word comes first. All bit patterns are valid values.

## Read and write

```blood
let item = antigen.parse("01234567-89AB-CDEF-FEDC-BA9876543210")?
assert item.hi == 0x0123456789abcdef
assert item.lo == 0xfedcba9876543210
assert item.text() == "01234567-89ab-cdef-fedc-ba9876543210"
assert item.format(.Simple, .Upper) == "0123456789ABCDEFFEDCBA9876543210"
let encoded = std.json.encode(item)
assert std.json.decode<antigen.Id>(encoded)? == item
```

`parse` takes a string; `parse_ascii` takes a byte slice. Both accept `.Simple`, `.Hyphenated`, `.Braced` and `.Urn` output, including mixed-case hex digits. Braces and the lowercase URN prefix require the hyphenated body. Whitespace, partial separators and trailing data fail with `antigen.Error`. `std.Show` and `std.Json` write lowercase hyphenated text. JSON input requires a string.

| Storage | Write | Read |
| --- | --- | --- |
| Network order, 16 bytes | `item.bytes()` | `antigen.Id.from_bytes(array)` or `antigen.Id.from_slice(slice)?` |
| Mixed endian, 16 bytes | `item.bytes_le()` | `antigen.Id.from_slice_le(slice)?` |
| Little-endian integer | `item.swap_bytes().bytes()` | `antigen.Id.from_bytes(array).swap_bytes()` |
| High and low words | `item.hi`, `item.lo` | `antigen.Id { hi, lo }` |
| 32/16/16/64-bit fields | `item.fields()` | `antigen.Id.from_fields(fields)` |

Mixed endian reverses the first three fields independently. The last eight bytes stay in network order. Slice inputs must contain exactly 16 bytes.

`Id.nil()` and `Id.max()` are the minimum and maximum values. Use `is_nil()`, `is_max()`, `variant()` and `version()` for inspection. `version()` recognizes both sentinels and versions 1–8. `version_num()` always returns the raw four bits, even for unassigned versions.

## Generate

```blood
let label = antigen.v5(antigen.URL, "https://example.org/bins/42")
assert label.version_num() == 5
assert label.variant() == .Rfc

provide { std.sys.Host } {
    let ticket = antigen.v4()?
    let stream = antigen.Generator.new()
    let first = stream.next()?
    let second = stream.next()?
    assert first < second
    assert ticket.version_num() == 4
}
```

- `v3` (MD5) and `v5` (SHA-1) use the namespace bytes followed by the exact name bytes. Choose `DNS`, `URL`, `OID`, `X500` or your own `Id`. Normalize names before calling if needed. Use these digests for naming only; they provide no authentication.
- `v4()` requests 16 bytes from `std.sys.Random`. `v4_from` accepts a caller-supplied 16-byte array. `v8` sets the version and variant on 16 application-defined bytes.
- `v7()` reads `std.sys.Clock` and `std.sys.Random`. `v7_from(ms, random)?` accepts unsigned Unix milliseconds and ten bytes. Both reserve 74 random bits. Use fresh system entropy for independent identifiers. Hosts without a live entropy provider can supply a service layer or pass secure random bytes directly.
- `Generator.next()` holds ordering state per instance. `next_at(ms, random)?` takes explicit inputs. If a candidate would repeat or sort earlier, the generator advances the last payload, carrying into logical milliseconds when necessary. At the final representable value it fails with `.Exhausted`. Failed calls leave the cursor unchanged.

Each generator owns one heap-allocated cursor. Pass the generator by `mut` or move it to transfer the stream. Keep one generator per ordered stream: explicitly cloning a cursor can produce duplicate identifiers. Separate streams and restarts have independent state.

The clock and entropy operations propagate operating system entropy failures. A negative Unix reading or a millisecond count exceeding 48 bits fails with `.Timestamp`. Fixed test layers are deterministic and unsuitable for live identifiers.

## Time and node fields

```blood
let instant = antigen.Timestamp { seconds: 1712345678, nanos: 123456789 }
let stamp = instant.gregorian(17, 0x010203040506)?
let ordered = antigen.v6(stamp)?
assert ordered.gregorian() == .Some(stamp)
assert instant.millis()? == 1712345678123
```

`v1` and `v6` accept a `Gregorian` with 60-bit ticks since 1582-10-15, a 14-bit sequence and a 48-bit node. `Gregorian.now(sequence, node)` reads the clock; callers manage the sequence for repeated readings and clock rollback. Invalid ticks fail with `.Timestamp`; invalid sequence or node values fail with `.Sequence`.

`timestamp()` extracts Unix seconds and fractional nanoseconds for versions 1, 6 and 7. The first two truncate to 100 ns and the last to milliseconds. Other versions return `.None`. `gregorian()` exposes node and sequence on versions 1 and 6. `unix_ms()` reads the version 7 time field directly.
