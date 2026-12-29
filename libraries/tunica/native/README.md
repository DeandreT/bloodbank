# tunica.native

Experimental, unaudited, memory-only stream TLS for Blood 0.0.26 on Linux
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

Provide `tunica.native.Provider` at the application boundary. Every client
checks the server's certificate chain, TLS purpose, validity and expected
DNS or IP subject alternative name against explicit trust anchors. A mutual
listener performs the same checks on the client. Supply a host alone, with any DNS name
already converted to ASCII. The client sends DNS names as SNI and omits SNI
for IP literals. `server.sni()` returns untrusted routing metadata. It does
not identify the client.

ALPN selection is required by default. Use `protocol` for one UTF-8 token
or `protocols` for ordered choices on `Policy` and `ServerPolicy`. The
server selects its first exact, case-sensitive match in the client's offer.
For example, these policies select `ink3`:

```blood
let client = tunica.native.Policy {
    peer: "hub.test", protocols: ["ink2", "ink1", "ink3"]
}
let listener = tunica.native.ServerPolicy {
    protocols: ["ink4", "ink3", "ink2"]
}
```

Each token takes 1–255 UTF-8 bytes. The encoded list can occupy up to
4,096 bytes, including one length byte per token. Empty entries, duplicates,
excess lengths and setting both fields to nonempty values fail locally
with `Configuration`. No token is truncated.

Set `allow_absent: true` on each endpoint that permits omission. With that
flag, leaving both fields empty omits the offer or disables selection.
Disjoint nonempty choices fail with `ApplicationProtocol` even when
both peers allow absence. A mandatory client rejects an absent selection
locally before it can send application bytes. After the handshake, use
`negotiated().protocol` to distinguish the selected token from `.None`.

`.Only13` is the default. `.Only12` fixes TLS 1.2. `.Both` allows 1.2 and
1.3 in the same handshake. A failed handshake never triggers a second
attempt with weaker settings. Sessions do not resume. There is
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

Pair `Connection.client` with `Connection.server` for mutual authentication.
The server requires the expected **client** name and the client's trust
anchors. A missing or invalid client identity fails admission.

For server authentication alone, use `verify_server` without client
credentials and `server_only` with the server's chain and key:

```blood
namespace sample

pub fn dial(roots: [u8]) -> tunica.native.Connection
    needs { tunica.native.Provider } fails { tunica.native.Error } {
    let policy = tunica.native.Policy { versions: .Both, peer: "hub.test",
        protocol: "ink1", allow_absent: true }
    tunica.native.Connection.verify_server(policy, roots)?
}

pub fn listen(chain: [u8], move key: std.bytes.Bytes) -> tunica.native.Connection
    needs { tunica.native.Provider } fails { tunica.native.Error } {
    let policy = tunica.native.ServerPolicy { versions: .Only12,
        protocol: "ink1", allow_absent: true }
    tunica.native.Connection.server_only(policy, chain, move key)?
}
```

The application selects the server identity before construction. There is
no SNI-based certificate switch or implicit default identity. `negotiated()`
returns the actual version, `Option<str>` ALPN selection and whether this
endpoint verified a peer certificate. The server-only listener reports
`peer_authenticated: false`; never grant client privileges based on its
handshake. `protocol()` returns `""` for absent ALPN.

Each `Connection` owns one SSL session. Arrange
`defer connection.close()` as soon as it is acquired. `close` consumes the
handle and releases resources even on cancellation. Finish graceful shutdown
before releasing a healthy session.

## Bounded pump

Move a fresh or fully drained connection into `Pump.new(move connection)`.
The pump owns the session. Arrange `defer driver.close()` immediately for
cancellation and cleanup. The application owns the transport and its input
buffer. No callback or transport handle is stored.

```blood
namespace sample

pub fn advance(mut driver: tunica.native.Pump, input: [u8]) -> (u64, tunica.native.Progress)
    needs { tunica.native.Provider } fails { tunica.native.Error } {
    let used = driver.feed(input)?
    let scratch: [u8; 1] = [0; 1]
    let (state, _) = driver.step(.Handshake, mut scratch)?
    (used, state)
}
```

- Retain `input[used..]`. After every step, including `.Done`, write from
  `driver.output()` and acknowledge only the accepted prefix with
  `driver.sent(count)`. This borrowed slice lasts until the next mutation.
  A blocked write leaves the suffix intact. Wait for writability before
  trying again. A step with outstanding output returns `.NeedOutput`.
- Each `step` attempts at most one public TLS operation and stages at most
  4096 bytes. On `.NeedInput`, wait for readable input after sending pending
  output. Bound `.Again` retries, enforce a deadline and yield when no bytes
  or state changed. The pump never waits internally.
- After `.Handshake` completes, inspect `driver.negotiated()`. `submit`
  copies a plaintext prefix up to 16 KiB. Keep the rest and step `.Flush`
  until `.Done`. Finish sending the output before submitting again.
  Overlapping submissions fail with `.State`.
- Step `.Read` with a nonempty destination, processing only the returned
  plaintext count. `.PeerClosed` means an authenticated close alert. Reply
  with `.Shutdown` and send the final bytes. After all transport input has
  been fed, `end_input()` signals EOF; continue stepping to distinguish
  `.Truncated` from clean closure. On fatal failure `collect()` can stage
  a pending alert. Cancel by consuming the pump with `close()` at any point.

### Write a whole buffer

After handshake and output drainage, call `driver.begin_write(mut data)?`
once. On success the pump takes the `std.bytes.Bytes` allocation and leaves
`data` empty. On refusal the caller keeps it. Limit the size of the buffer
you give the pump: it retains that allocation until completion or `close()`.
An empty buffer needs one `write_step()` and submits no plaintext.

```blood
namespace sample

// Call once to start. Resume with driver.write_step(), even after a short write.
pub fn start_write(mut driver: tunica.native.Pump, mut data: std.bytes.Bytes)
    -> tunica.native.Progress needs { tunica.native.Provider } fails { tunica.native.Error } {
    driver.begin_write(mut data)?
    driver.write_step()?
}
```

`driver.submitted()` counts plaintext copied into the session since the last
successful `begin_write`. For 16,385 bytes it starts at 16,384. Each step
queues at most one more prefix and attempts at most one flush. The last byte
can be submitted while its output is still pending.

Inspect `output()` after each step. Call `sent(n)` only for bytes accepted
by the transport. On `.NeedOutput`, resume after making room; on `.NeedInput`,
send pending output and feed incoming bytes before retrying. Bound `.Again`
retries as above. Resume the same pump with `write_step()` until `.Done`:
all plaintext has been submitted, flushed and its output acknowledged locally.
Only the peer can confirm receipt. Keep any further transport flush separate.

If a caller cancels a wait, first account for every known successful transport
write with `sent(n)`. A helper borrowing the pump can then return without
closing it. Resume the same pump with `write_step()` and send only the
remaining `output()` suffix. Do not call `begin_write` again or replay the
original buffer. If the accepted count is unknown, the pump cannot infer it.

While active, another `begin_write`, `submit` or ordinary `step` fails with
`.State`. After `.Done` use the pump normally; `write_step` without an active
write fails with `.State`. On fatal failure use `collect()` for pending output
as above. `close()` is terminal: it consumes the pump and session, discards
the unsent remainder and cannot retract bytes already handed to the transport.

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
