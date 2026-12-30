# crossmatch.provider

This optional Blood 0.0.27 package uses OpenSSL EVP on Linux. It needs C11,
OpenSSL 3 or newer development headers and a matching `libcrypto` at runtime.
The bindings are experimental and unaudited. Do not use in production.

| Stream | EVP digest | Raw output |
| --- | --- | --- |
| `Sha224` | `SHA2-224` | `[u8; 28]` |
| `Sha512T224` | `SHA2-512/224` | `[u8; 28]` |
| `Sha512T256` | `SHA2-512/256` | `[u8; 32]` |

## Access

An application using only this provider can set `caps: []`. Allow native
code on the direct dependency. For a workspace member, use:

```blood
Dep { name: "crossmatch.provider", caps: [], allow_ffi: true }
```

For Git, use this dependency entry for both examples below. The pinned
revision includes `DigestSink.open` and `Algorithm.stream`.

```blood
Dep {
    name: "crossmatch.provider"
    source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be", path: "libraries/crossmatch/provider" }
    caps: []
    allow_ffi: true
}
```

For an indirect dependency, grant `allow_ffi: true` on the full `Grant.via`
path in the application root. Set `Grant.source` to `.Git` with the URL and
path above, omitting `rev`. The package requests no Blood host capabilities.
Its six native operations are private to the package. The C binding and
OpenSSL run with process privileges, including access to OpenSSL configuration
and provider modules. Only enable them in a trusted environment.

## One-shot and streaming

Provide `crossmatch.provider.OpenSsl` at the program or test root:

```blood
test "two chunks and a shared prefix" {
    provide { crossmatch.provider.OpenSsl } {
        let expected = crossmatch.provider.Sha512T256.digest("sensor/7")?
        let h = crossmatch.provider.Sha512T256.new()?
        defer h.close()
        h.update("sensor/")?
        let other = h.try_clone()?
        defer other.close()
        h.update("7")?
        other.update("8")?
        let first = h.finalize_reset()?
        let second = other.finalize_reset()?
        assert std.enc.hex_str(first) == std.enc.hex_str(expected)
        assert std.enc.hex_str(second) == std.enc.hex_str(crossmatch.provider.Sha512T256.digest("sensor/8")?)
    }
}
```

Each stream owns a native context. `update` borrows its input only for the
call. `try_clone` copies the running digest into an independent context.
`reset` discards the message. `finalize_reset` returns the digest and starts
an empty message. Schedule `defer h.close()` immediately for reusable streams.
Alternatively, `finalize()` consumes and closes the stream on success or
failure. Use only one consuming operation per stream. `output_size()` returns
the width in bytes without opening a stream.

`Error.Unavailable` means the configured provider could not supply the named
method. The binding honors OpenSSL's default property policy. It checks the
method width and the number of bytes written. Initialization, copying,
updating, finalizing and resetting have distinct failure variants. A failed
copy leaves the source intact. After an update or finalization failure, reset
successfully before reuse or close the stream. A failed reset also requires
another reset or close.

## Select a provider stream at runtime

`Algorithm.parse` accepts `SHA-224`, `SHA-512/224`, `SHA-512/256` and the
corresponding dotted decimal OIDs. A selector identifies one specific method,
even when two methods have the same output size. `a.stream()?` opens a live
stream for the selected algorithm. `DigestSink.open(id)?` performs both steps
before the first write. An unknown identifier fails with `Unsupported`; a
failed method lookup propagates `Error.Unavailable`. There is no fallback.

```blood
priv fn packet() -> crossmatch.provider.Stream
    needs { crossmatch.provider.OpenSsl }
    fails { crossmatch.provider.Unsupported, crossmatch.provider.Error } {
    let sink = crossmatch.provider.DigestSink.open("SHA-512/224")?
    errdefer sink.close()
    let _ = sink.write("packet/")?
    sink.flush()
    let _ = sink.write("17")?
    crossmatch.provider.DigestSink.into_stream(move sink)
}

test "continue from a packet prefix" {
    provide { crossmatch.provider.OpenSsl } {
        let s = packet()?
        defer s.close()
        s.update("/end")?
        let out = [0u8; 28]
        s.finalize_into_reset(mut out)?
        let expected = crossmatch.provider.Sha512T224.digest("packet/17/end")?
        assert std.enc.hex_str(out) == std.enc.hex_str(expected)
    }
}
```

Generic producers take `W: crossmatch.provider.ByteWriter + ?Discard` by
mutable borrow and call `crossmatch.provider.write_bytes(mut writer, data)?`
with `needs { crossmatch.provider.OpenSsl }` and `fails { crossmatch.provider.Error }`.
Implement `into_stream` and `from_stream` only for wrappers that can round-trip
through the live stream without losing state. Each write restores the wrapper
before reporting an error. Concrete sinks also support `sink.write(data)?`.
Both forms return the full byte count on success. `ByteWriter.flush` adds
no bytes. Close an unused sink;
after `into_stream`, its caller owns the stream. `try_clone` opens an
independent copy. `reset` discards the current message.

Pass exactly `s.algorithm().output_size()` bytes to either output method.
`finalize_into_reset` preserves the message for retry on `OutputSize` and
starts an empty message on success. After a provider failure reset or close
the stream. `finalize_into` always consumes and closes it. Both methods
publish output only after success.

Run `blood test` from this directory on a compatible native host. The tests
exercise published digest values, binary chunks around padding and block
boundaries, state copies, reuse and unavailable selection.
