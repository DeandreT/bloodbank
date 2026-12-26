# crossmatch.provider

This optional Blood 0.0.23 package uses OpenSSL EVP on Linux. It needs C11,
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

The revision below is a basic example. If you use additional APIs, pin a
commit that contains them.

For Git, add this field to the `crossmatch.provider` entry:

```blood
source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "18ea1a46f94702c5d33b9d1a18c681278c72ab75", path: "libraries/crossmatch/provider" }
```

For an indirect dependency, grant `allow_ffi: true` on the full `Grant.via`
path in the application root. The package requests no Blood host capabilities.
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

Run `blood test` from this directory on a compatible native host. The tests
exercise published digest values, binary chunks around padding and block
boundaries, state copies, reuse and unavailable selection.
