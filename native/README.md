# tunica.native

Experimental, unaudited, memory-only stream TLS for Blood 0.0.23 on Linux
with OpenSSL 4. **Do not use in production.** This optional package has its
own manifest and requires explicit authorization to execute native code.

## Trust boundary

Select the `native` package directory and grant the dependency
`allow_ffi: true`. For an indirect dependency use a root `Grant` for its
full dependency path. The package declares `caps: []`; it requests no Blood
network, clock, filesystem or randomness services. Native code runs with
process privileges. OpenSSL uses its own entropy, time and process
configuration. Use a controlled process with trusted provider configuration.
Linux needs C11, development headers and matching `ssl` and `crypto` link
and runtime libraries. Callbacks stay inside C.

Provide `tunica.native.Provider` at the application boundary. Both endpoints
authenticate the other certificate chain, TLS purpose, validity and expected
DNS or IP subject alternative name. Supply a host alone, with any DNS name
already converted to ASCII. The client sends DNS names as SNI and omits SNI
for IP literals. `server.sni()` returns untrusted routing metadata. It does
not identify the client.

Every connection requires one exact UTF-8 ALPN token (1–255 bytes). Both
endpoints must select it. `.Only13` is the default. `.Only12` and `.Both`
set exact or inclusive TLS version bounds. Sessions do not resume. There is
no early data, renegotiation, online revocation check or network adapter.

## Construct a connection

Pass separate byte sequences for explicit trusted CA certificates and the
local identity. Each sequence consists of concatenated DER certificates, with
the identity leaf first followed by any intermediates. Each sequence is
limited to 256 KiB; at most 64 anchors and 10 chain certificates are accepted.
Supply one matching unencrypted PKCS#8 DER credential (at most 64 KiB) in
an owned `std.bytes.Bytes`. The constructor wipes that buffer on return,
including failures. Manage any other copies in the application.

```blood
namespace sample

pub fn connect(roots: [u8], certificates: [u8], move credential: std.bytes.Bytes)
    -> tunica.native.Connection needs { tunica.native.Provider } fails { tunica.native.Error } {
    let policy = tunica.native.Policy { peer: "hub.test", protocol: "ink1" }
    tunica.native.Connection.client(policy, roots, certificates, move credential)?
}
```

Use `Connection.server` with the expected **client** name and the client's
trust anchors. Each `Connection` owns one SSL session. Arrange
`defer connection.close()` as soon as it is acquired. `close` consumes the
handle and releases resources even on cancellation. Finish graceful shutdown
before releasing a healthy session.

## Drive the transport

1. Call `handshake()` on each side. After every operation, drain ciphertext
   with `drain(mut output)` and retain bytes until the transport accepts them.
   Pass received ciphertext to `feed(bytes)`; remove only the returned count.
   Each BIO direction holds 4096 bytes. A zero count means no progress.
2. Retry the active operation on `.NeedInput` or `.NeedOutput` after moving
   data in the indicated direction. Always drain pending output, including
   final flights and alerts. Impose an external deadline and work budget.
   Avoid simultaneous large writes without servicing incoming records.
3. Only `.Done` from `handshake()` permits application I/O. Inspect `version()`
   and `protocol()` then. With TLS 1.3 a client can finish before learning
   whether the server accepted its identity. Wait for an application response
   before assuming the server accepted a request.
4. `queue(data)` copies a prefix of at most 16384 bytes. Drive `flush()` to
   `.Done` before queueing more, reading or shutting down. Native storage
   preserves the exact pending bytes across retries. `read(mut buffer)` takes
   a nonempty destination and returns progress plus the plaintext count.
   Process only the returned prefix on `.Done`. On `.PeerClosed`, respond
   with `shutdown()`. If a read needs output, drain and retry **read**
   until it completes, reaches peer closure or needs input. While that retry
   is outstanding, writes and shutdown return `.State`. Ordinary `.NeedInput`
   from a read allows writes. No caller buffer is retained. Feed, drain,
   transport EOF and consuming cleanup remain available during retries.
5. Finish outstanding reads and writes before initiating `shutdown()`. Repeat
   until `.Done`, then drain the final bytes. `.Again` means incomplete:
   retry shutdown promptly after draining, even without additional input.
   Bound those retries and enforce a deadline. At transport EOF, feed all
   accumulated bytes first, call `end_input()`, and continue the active
   operation. Unexpected EOF raises `.Truncated`. On fatal failure, drain
   any alert and consume the connection with `close()`; skip `shutdown()`.
   `.State` indicates an operation attempted in the wrong phase.

The optional `streamlab` workspace member contains the offline synthetic
checks and their staging instructions. This package links only `stream.c`.

MIT licensed.
