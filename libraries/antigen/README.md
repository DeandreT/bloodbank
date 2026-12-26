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

`parse` takes a string; `parse_ascii` takes a byte slice. Both accept `.Simple`, `.Hyphenated`, `.Braced` and `.Urn` output, including mixed-case hex digits. Braces and the URN prefix require the hyphenated body. URN prefix letters accept any ASCII case. Formatting always emits the lowercase prefix, even with uppercase hex digits. Use `parse_strict` or `parse_ascii_strict` to require the lowercase prefix on input. Both strict parsers still accept mixed-case hex digits.

Whitespace, partial separators and trailing data fail with `antigen.Error`. `std.Show` and `std.Json` write lowercase hyphenated text for `Id`. JSON input requires a string.

| Storage | Write | Read |
| --- | --- | --- |
| Network order, 16 bytes | `item.bytes()` | `antigen.Id.from_bytes(array)` or `antigen.Id.from_slice(slice)?` |
| Mixed endian, 16 bytes | `item.bytes_le()` | `antigen.Id.from_slice_le(slice)?` |
| Little-endian integer | `item.swap_bytes().bytes()` | `antigen.Id.from_bytes(array).swap_bytes()` |
| High and low words | `item.hi`, `item.lo` | `antigen.Id { hi, lo }` |
| 32/16/16/64-bit fields | `item.fields()` | `antigen.Id.from_fields(fields)` |

Mixed endian reverses the first three fields independently. The last eight bytes stay in network order. Slice inputs must contain exactly 16 bytes.

`Id.nil()` and `Id.max()` are the minimum and maximum values. Use `is_nil()`, `is_max()`, `variant()` and `version()` for inspection. `version()` recognizes both sentinels and versions 1–8. `version_num()` always returns the raw four bits, even for unassigned versions.

## Required identifiers

Use `NonNil` when a record requires an identifier with at least one bit set. `NonNil.new(id)?` checks an existing value. `NonNil.parse` accepts the same forms as `parse`. To enforce a lowercase URN prefix as well, pass the result of `parse_strict` to `NonNil.new`.

```blood
let key = antigen.NonNil.parse("00000000-0000-0000-0000-000000000001")?
let data = key.bytes()
assert antigen.Encoding.Fixed.decode_non_nil(data)? == key
assert antigen.Encoding.Binary.decode_non_nil(data)? == key
assert antigen.Encoding.Readable.decode_non_nil(key.id().text())? == key
assert std.json.decode<antigen.NonNil>(std.json.encode(key))? == key
```

`decode_non_nil` takes the payload after the reader validates the token and removes framing. Both binary modes require exactly 16 network-order bytes. Incorrect lengths fail with `.Length`; a valid all-zero value fails with `.Nil`. Every other bit pattern is allowed, including the maximum value. Ordering follows `Id`. Use `key.id()` to retrieve the original value. Ordinary `Id` fields continue to accept zero.

Use `NonNil` directly in JSON records. Missing, null, malformed and all-zero fields fail with `std.json.Bad`. `key.write_field` selects canonical text or length-delimited bytes. Use `key.compact()` for a fixed field or `key.as_text(form)` to select a text layout. These produce ordinary output adapters; validate incoming fields with `decode_non_nil`.

## Records and field encodings

Use `Id` directly in a record with `@derive(std.Json)`. For a field that retains its text layout, use `antigen.Text`. Decoding validates the same four forms as `parse`. Re-encoding normalizes hex digits to lowercase.

```blood
let id = antigen.Id { hi: 0x0001020304050607, lo: 0x08090a0b0c0d0e0f }
let label = id.as_text(.Braced)
let json = std.json.encode(label)
assert json == "\"{00010203-0405-0607-0809-0a0b0c0d0e0f}\""
assert std.json.decode<antigen.Text>(json)? == label
assert std.json.decode<antigen.Id>(json)? == id

let fixed = id.compact()
assert fixed.data[0] == 0 && fixed.data[15] == 15
assert antigen.Compact.from_slice(fixed.data)?.id() == id
```

Implement `antigen.FieldWriter` on an in-memory encoder and call `value.write_field(mut writer)`. The encoder supplies `human_readable`, `string_field`, `byte_field` and `fixed_field`. The following table shows which operation the adapter selects:

| Field type | Readable writer | Binary writer |
| --- | --- | --- |
| `Id` or `NonNil` | `string_field`, lowercase hyphenated | `byte_field`, length-delimited 16-byte payload |
| `Text` | `string_field`, selected form | `string_field`, selected form |
| `Compact` | `fixed_field`, array of 16 octets | `fixed_field`, exactly 16 octets without a length prefix |

The writer adds tags, quoting and length framing. A binary record with a one-byte length uses 17 bytes for an `Id` field and 16 for a `Compact` field. Both payloads use network order. `Compact.data` is an owned `[u8; 16]`. The writer interface buffers fields in memory; finish fallible I/O separately.

The reader checks the token type and framing first. Pass only the unquoted string contents to `antigen.Encoding.Readable.decode(data)?`, the declared byte payload to `antigen.Encoding.Binary.decode(data)?`, or the fixed array to `antigen.Encoding.Fixed.decode(data)?`. Both binary paths reject any size other than 16. The adapter never guesses a representation from the payload. See [field_tests.blood](field_tests.blood) for a record writer and byte-level examples.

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

`v1` and `v6` accept a `Gregorian` with 60-bit ticks since 1582-10-15, a 14-bit sequence and a 48-bit node. `Gregorian.now(sequence, node)` reads the clock with an explicit caller-managed sequence. Invalid ticks fail with `.Timestamp`; invalid sequence or node values fail with `.Sequence`.

For repeated generation, keep one `Sequence` per node and pass it by `mut` to producers. Call `at` once per event with a supplied timestamp, or `now()` to read `std.sys.Clock`. Share a stamp across layouts only when both describe the same event.

```blood
let stream = antigen.Sequence.new(0x021122334455, 7)?
let t = antigen.Timestamp { seconds: 42, nanos: 800 }
let event = stream.at(t)?
let first = antigen.v1(event)?
let ordered = antigen.v6(event)?
assert first.gregorian() == ordered.gregorian()
let second = antigen.v1(stream.at(t)?)?
assert first != second
```

`Sequence.new(node)` starts at zero. `Sequence.random(node)?` draws the initial 14 bits from `std.sys.Random` and propagates entropy failures. A new highest tick starts at the initial sequence. Equal or earlier readings keep their measured ticks and try the next sequence, wrapping at 16,384 and skipping unsafe choices.

Each sequence number can only be reused at a strictly later tick than its last use. This prevents duplicates within one context even when the clock repeatedly revisits earlier peaks. If every sequence has already been used at or after the requested tick, the call fails with `.Exhausted`. A reading above the previous peak always restores availability. Invalid timestamps and failed reservations leave the history unchanged.

The context uses a 256 KiB table of minimum safe ticks. Selecting and updating a sequence each take at most 14 tree levels; checking exhaustion takes one lookup. Clock rollback can reverse sort order. Keep one owner: cloning or restarting a context can repeat identifiers. Processes and independent contexts must coordinate node assignments separately.

`timestamp()` extracts Unix seconds and fractional nanoseconds for versions 1, 6 and 7. The first two truncate to 100 ns and the last to milliseconds. Other versions return `.None`. `gregorian()` exposes node and sequence on versions 1 and 6. `unix_ms()` reads the version 7 time field directly.
