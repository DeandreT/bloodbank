# crossmatch

Hash byte sequences in Blood 0.0.26. Each algorithm accepts a complete message
or a stream of chunks and returns a fixed-size array of raw bytes.

**Experimental and unaudited. Do not use in production.** All hashing runs in
`std.crypto`. The package needs no host services or external dependencies.

| Type | Output | Block size |
| --- | --- | --- |
| `Sha256` | `[u8; 32]` | 64 bytes |
| `Sha384` | `[u8; 48]` | 128 bytes |
| `Sha512` | `[u8; 64]` | 128 bytes |

## Hash a complete message

```blood
let raw = crossmatch.Sha256.digest("sample/42")
let label = std.enc.hex_str(raw)
assert label.len() == 64
assert crossmatch.Sha256.output_size() == 32
```

Inputs borrow `[u8]`. Strings supply their UTF-8 bytes; arrays, slices,
`Vec<u8>` and `std.bytes.Bytes` also work. No delimiter or length prefix is
inserted between chunks. Empty chunks have no effect.

## Stream and reuse

```blood
let h = crossmatch.Sha512.new()
h.update("sample/")
h.update("42")
let first = h.finalize_reset()
assert std.enc.hex_str(first) == std.enc.hex_str(crossmatch.Sha512.digest("sample/42"))

let out: [u8; 64] = [0u8; 64]
h.update("next")
h.finalize_into_reset(mut out)
assert std.enc.hex_str(out) == std.enc.hex_str(crossmatch.Sha512.digest("next"))
```

`reset()` discards the current message. Both operations ending in `_reset`
finish the message and restore the empty state. `finalize()` consumes the
state and returns the digest. `finalize_into(mut out)` consumes it and fills
an array whose width must match the algorithm.

## Share a prefix

```blood
let prefix = crossmatch.Sha384.new_with_prefix("reading/")
let left = prefix.clone().chain_update("east")
let right = prefix.chain_update("west")
let east = left.finalize()
let west = right.finalize()
assert std.enc.hex_str(east) == std.enc.hex_str(crossmatch.Sha384.digest("reading/east"))
assert std.enc.hex_str(west) == std.enc.hex_str(crossmatch.Sha384.digest("reading/west"))
```

`clone()` copies the running state, including any partial block. Each
`chain_update` takes ownership and returns the updated state. Resetting a
prefixed state clears the prefix too.

## Generic consumers

`Digest<T>` provides `update`, `reset`, `finalize` and `finalize_reset`.
The caller chooses the algorithm and its result type together:

```blood
pub fn pair<T, H: crossmatch.Digest<T>>(move h: H, a: [u8], b: [u8]) -> T {
    crossmatch.Digest.update(mut h, a)
    crossmatch.Digest.update(mut h, b)
    crossmatch.Digest.finalize(move h)
}
```

## Choose a stream at runtime

`Algorithm.parse` accepts the exact names `SHA-256`, `SHA-384`, `SHA-512`
and their dotted decimal OIDs. Other identifiers fail with `Unsupported`.
`algorithm()` identifies the active stream; `output_size()` gives its byte
width. This example hashes a record assembled by a generic producer:

```blood
priv fn write_record<W: crossmatch.ByteWriter>(mut w: W) {
    let _ = crossmatch.ByteWriter.write(mut w, "sector/")
    crossmatch.ByteWriter.flush(mut w)
    let _ = crossmatch.ByteWriter.write(mut w, "17")
}

test "record with a selected digest" {
    let sink = crossmatch.DigestSink.open("2.16.840.1.101.3.4.2.2")?
    write_record(mut sink)
    let s = crossmatch.DigestSink.into_stream(move sink)
    let out = [0u8; 48]
    s.finalize_into(mut out)?
    assert std.enc.hex_str(out) == std.enc.hex_str(crossmatch.Sha384.digest("sector/17"))
}
```

Each `write` absorbs the whole slice and returns its byte count, including
zero for empty input. `flush` is a no-op. Extraction transfers the live stream,
so you can continue with `update`, branch with `clone()` or discard the
message with `reset()`. To start directly, call `Algorithm.parse(id)?.stream()`.

Both output methods require an exact slice length. `finalize_into_reset`
preserves the input and destination on `OutputSize` and starts an empty
message on success. `finalize_into` consumes the stream even on a width
error. Neither method writes outside the supplied slice.

## Feed a writer from short reads

The [scripted reader example](reader_tests.blood) opens a `DigestSink` by
name and writes only the bytes returned by each successful read. The reader
returns `a`, reports an interruption, returns `bc`, then signals EOF. The
loop retries the interrupted read without writing the previous buffer again.
The result matches a single call to `Algorithm.digest_into` with `abc`.

A permanent error stops the loop immediately. The caller still owns the
sink, so it can inspect the digest of the accepted prefix `a`. Discard that
partial result when the application requires a complete message.

## Limits

The backend determines acceleration and message length limits. Keep each
SHA-256 message below 2^61 bytes and each SHA-384 or SHA-512 message below
2^64 bytes, including all chunks. Counter overflow or a failed backend
precondition can trap. SHA-224, SHA-512/224 and SHA-512/256 are unavailable
in this version of `std.crypto`.

For SHA-224, SHA-512/224 and SHA-512/256, see the optional
[OpenSSL provider package](provider/README.md).

The tests in `digest_tests.blood` cover published known answers, binary
input, split points around block and padding boundaries, independent clones,
and buffer reuse. Run them with `blood test` from the package root.

MIT licensed. See [LICENSE](LICENSE).
