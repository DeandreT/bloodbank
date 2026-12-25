# Tetramer

Encode binary data as hexadecimal and decode ASCII digit pairs in Blood 0.0.23.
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

## Workspace

`lib/` contains package `tetramer`. The separate `demo/` member depends on it
by workspace name. From the repository root:

```sh
blood test
blood check
blood lint
blood build tetramer.demo.main -o ./tetramer-demo
./tetramer-demo
```

The demo checks a binary round trip and exits silently with status zero on success.

[MIT license](LICENSE)
