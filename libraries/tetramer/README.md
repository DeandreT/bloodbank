# Tetramer

Encode binary data as hexadecimal and decode ASCII digit pairs in Blood 0.0.26.
The library uses only the standard library and requires no host capabilities.

```blood
let data = b"\x00\xab\xff"
assert tetramer.encode(data) == "00abff"
assert tetramer.encode_upper(data) == "00ABFF"
let bytes = tetramer.decode("00AbFf")?
assert std.bytes.eq(bytes, data)
```

Inputs borrow `[u8]`, so strings, byte arrays and byte vectors work directly.
`encode` and `encode_upper` return `str`; `decode` returns `Vec<u8>`.
Empty input produces empty output. Decoding accepts `0–9`, `a–f` and `A–F`
in any combination, with no prefix, whitespace or separators.

For fixed-size data or reusable storage, pass an exact-size writable slice:

```blood
let digits: [u8; 4] = [0; 4]
tetramer.encode_into(b"\xa0\x07", mut digits)?
assert std.bytes.eq(digits, "a007")
tetramer.encode_upper_into(b"\xa0\x07", mut digits)?
let out: [u8; 2] = [0; 2]
tetramer.decode_into(digits, mut out)?
assert std.bytes.eq(out, b"\xa0\x07")
```

The buffer operations allocate no output storage. They report `tetramer.Error`
in this order:

1. `OddLength`: decoding needs an even number of input bytes.
2. `InvalidLength`: encoding needs exactly two output bytes per input byte;
   decoding needs exactly one per pair. Both length errors leave output untouched.
3. `InvalidCharacter { byte, at }`: `byte` is the first invalid input byte and
   `at` is its zero-based byte offset. `decode_into` writes only complete pairs
   before the error. The failing pair and the rest of the buffer stay unchanged.

## Typed conversions

Choose the result type at the call site. For example, a device record carries
a two-byte station code and a variable-length reading:

```blood
let station = tetramer.from_hex<[u8; 2]>("00aF")?
let reading = tetramer.from_hex<Vec<u8>>("ff008A")?
assert std.bytes.eq(station, b"\x00\xaf")
assert tetramer.to_hex(station) == "00af"
assert tetramer.to_hex_upper(reading) == "FF008A"
```

`ToHex.hex_bytes` borrows a value's bytes in wire order. `FromHex.from_hex`
constructs the requested type. Both traits support `Vec<u8>`, `std.bytes.Bytes`
and byte arrays of length **0, 1, 2, 3, 4, 6, 8, 12, 16, 20, 24, 28, 32, 33,
48, 64 or 65**.
`ToHex` also accepts a borrowed `[u8]`. Use `decode_into` for other array
widths. Each fixed conversion decodes into a local array and returns it only
on success. A two-byte destination rejects `"af"` with `InvalidLength`.
See [the rack label example](demo/label_tests.blood) for a domain type that
uses both traits across the package boundary.

## JSON string fields

`read_json` reads one value at a `std.json.Cursor`. `push_json` appends
one quoted value to an existing buffer. Select `.Lower` or `.Upper` on
output; both accept mixed case on input.

```blood
let record = std.json.Cursor.new("{\"station\":\"00aF\"}")
let station = tetramer.read_json<[u8; 2]>(record.field("station")?)?
let out = std.bytes.Bytes.new()
out.push_bytes("{\"station\":")
tetramer.push_json(mut out, station, .Upper)?
out.push_byte('}')
assert std.bytes.eq(out, "{\"station\":\"00AF\"}")
```

The caller handles document validation, keys and separators. Invalid JSON
strings and non-string values raise `std.json.Bad`. Valid strings use the
codec errors above, with offsets in the unescaped UTF-8 bytes. For example,
`"ff\u00e9"` fails on byte `0xc3` at offset 2. Plain strings borrow the
cursor's bytes; escaped strings use an owned string for unescaping.

The writer checks length arithmetic before growing the buffer and writes
digits directly between the quotes. The buffer may allocate when it grows.
Owned text and variable-size results can allocate too. The package uses
the standard runtime throughout; it has no separate allocator-free profile.

## Workspace

For a Git dependency, use the package name `tetramer` and the path
`libraries/tetramer/lib` relative to the bloodbank repository root.

For local development, `workspace.blood` lists `lib/` and `demo/` as
members. The demo depends on `tetramer` by name. Run these commands
from `libraries/tetramer/`:

```sh
blood test
blood check
blood lint
blood build tetramer.demo.main -o ./tetramer-demo
./tetramer-demo
```

The demo checks a binary round trip and exits silently with status zero on success.

[MIT license](LICENSE)
