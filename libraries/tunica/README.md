# Tunica

Tunica drives TLS 1.3 client and server connections over caller-owned byte
buffers. The official Blood `tls` package handles certificates, signatures,
handshakes, key updates and record protection. **Both the provider and this
library are experimental and unaudited. Do not use them in production.**

## Choose a package

| Package directory | API and authentication | Offline checks |
| --- | --- | --- |
| This directory | `tunica`: TLS 1.3 streams with server authentication | `blood test config_tests.blood connection_tests.blood --engine native` |
| [native/](native/README.md) | `tunica.native`: TLS 1.2, TLS 1.3 or both, with server-only or mutual certificate authentication | [streamlab/](streamlab/README.md) |
| [quic/](quic/README.md) | `tunica.quic`: QUIC v1 over TLS 1.3, with server authentication and optional client authentication | [quic/checks/](quic/README.md#stage-the-standalone-native-tests) |

The root package needs no native transport grant. To opt in, select the
desired package directory as a dependency, grant `allow_ffi: true` on that
dependency and provide `tunica.native.Provider` or `tunica.quic.Native` at
the application boundary. In a workspace with the package already present,
use `Dep { name: "tunica.native", caps: [], allow_ffi: true }` or
`Dep { name: "tunica.quic", caps: [], allow_ffi: true }`.

For Git, choose one of these entries for `deps`. An application using
only that backend can set `caps: []`.

```blood
Dep {
    name: "tunica.native"
    source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be", path: "libraries/tunica/native" }
    caps: []
    allow_ffi: true
}
```

```blood
Dep {
    name: "tunica.quic"
    source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be", path: "libraries/tunica/quic" }
    caps: []
    allow_ffi: true
}
```

Both optional packages are experimental. They require Linux, C11 and
matching OpenSSL 4 development and runtime libraries. QUIC targets Linux
x86-64 with OpenSSL 4.1.1, ngtcp2 1.26.0 and its OpenSSL adapter. Native
code runs with process privileges.

For mutual authentication in `tunica.native`, pair `Connection.client` with
`Connection.server`. Both sides supply a certificate chain and matching key,
and the server requires a trusted client certificate for the expected name.
For server authentication alone, pair `Connection.verify_server` without
client credentials with `Connection.server_only` using the server's chain
and key. Both client constructors verify the server's chain against explicit
trust anchors and check the expected DNS name or IP address.

Native streams require ALPN selection by default. Keep `protocol` for one
exact token or use `protocols` for an ordered list. The server selects the
first token in its own list that the client also offers. Set `allow_absent: true`
on each endpoint that permits no selection. With that flag, leaving both
fields empty omits the offer or disables selection. Disjoint nonempty lists
still fail even when both endpoints allow absence.

QUIC requires one negotiated ALPN value.

Stream I/O has 4 KiB queues in each direction and a 16 KiB pending write.
QUIC retains up to 256 KiB of accepted stream bytes per connection.
Applications own transport, deadlines and cleanup. Neither package
supplies a socket driver.

The check packages use fresh in-memory identities. Follow their staging
instructions in separate temporary workspaces; do not add their fixture
sources or grants to an application.

## Default package

Use Blood 0.0.27. Run `blood pkg lock` to resolve the release dependency,
then `blood test`. Set `caps: [.Clock, .Fs, .Random]` on the application
and its `tunica` dependency. If you use `tls` types directly, add `tls` as
an official dependency with `caps: [.Fs]`. If `tls` is only indirect, put
`Grant { via: ["tunica", "tls"], source: .Blood, caps: [.Fs] }` in the root `grants`.

## Configure a client

```blood
namespace sample

pub fn connect(bundle: [u8]) -> tunica.Handshake
    needs { std.sys.Clock, std.sys.Random }
    fails { tunica.ConfigError, tls.BadServerName, tls.Error, std.os.Errno, tunica.ShortRandomRead } {
    let client = tunica.Client.from_pem("lab.test", bundle, tunica.Policy { alpn: ["sample/1"] })?
    defer client.close()
    client.start()?
}
```

Use `Client.system(host, policy)` with `std.sys.TlsRoots` for system trust.
For individual DER certificates, create `tls.TrustStore.new()`, call
`roots.insert_der(der)?` for each anchor, then call
`tunica.Client.new(host, move roots, tunica.Policy {})?`. The PEM loader can
skip unsuitable anchors; use `tls.TrustStore.from_pem(bundle)?` and inspect
`skipped()` before passing the store to `Client.new` if this matters.
Empty stores fail. No constructor disables certificate validation.

Use just the intended host name or address. The provider sends DNS names
as SNI and checks the certificate's DNS subject alternative names. IP
literals use address matching and omit SNI. Use `std.sys.Clock.Live` and
`std.sys.Random.Live` for real connections; the calling application controls
these services. Every start requests fresh entropy.

## Configure a server

```blood
namespace sample

pub fn listener(chain: [u8], move credential: Vec<u8>) -> tunica.Server
    fails { tls.ServerConfigError, tunica.ConfigError } {
    defer std.crypto.Wipe.wipe_in_place(mut credential)
    let identity = tls.ServerIdentity.from_pem(chain, credential, ["lab.test"])?
    tunica.Server.single(move identity, tunica.Policy { alpn: ["sample/1"] })?
}
```

Supply the leaf-first PEM chain and matching signing credential from
application-managed storage. `Server.single` serves the same identity for
all names. For multiple identities, build `Vec.new_linear<tls.ServerIdentity>()`,
use `push_linear(move identity)` and call
`tunica.Server.new(move identities, .None, tunica.Policy {})?`. An unmatched
DNS name then fails; absent SNI selects the first identity. `.Some(index)`
chooses an explicit fallback. Call `server.start()?` for each new connection.
Close each reusable client and server when finished. Existing handshakes keep
their own references.

## Drive the connection

```blood
namespace sample

pub fn send(mut connection: tunica.Connection, mut outgoing: std.bytes.Bytes)
    fails { tunica.Closed, tls.Error } {
    connection.write("parcel", mut outgoing)?
}
```

1. Keep separate `std.bytes.Bytes.new()` receive and send buffers per
   endpoint. Call `handshake.advance(mut received, mut outgoing)?` immediately
   on the client. On `.Waiting { next }`, retain `next` and advance it
   when more bytes arrive. On `.Ready { connection }`, keep the connection.
   Send pending bytes after every step, including the final flight. Remove
   only the prefix actually sent with `outgoing.consume(n)`.
2. Check `connection.alpn()` before dispatching application traffic. An
   empty offer allows no selection. The server prefers its first common
   protocol. Offers use UTF-8 strings of 1–255 bytes each, unique within
   a 4096-byte encoded list. `suite()` and `group()` expose negotiated
   parameters. `server_certificate()` returns the client's validated peer
   summary, including path length and expiry.
3. Drain leftover handshake input first. `connection.read(mut received,
   mut plaintext, mut outgoing)?` processes one record. Continue on `.Data`
   or `.Handled`, receive more on `.NeedMore`, and answer `.PeerClosed`
   with `connection.close(mut outgoing)`. `write` appends encrypted records.
   `update_keys(.Requested, mut outgoing)?` requests reciprocal rotation.
   Flush output from reads too. Bound buffers and enforce timeouts in the
   transport.
4. Drain input before reporting transport EOF with `eof()`. Missing
   `close_notify` raises `tls.Error.Truncated`. Handshake failure consumes
   the handshake. On fatal record errors, flush any pending alert and
   `connection.abort()`. Use `abort()` for cancellation or `close` for
   graceful shutdown, then flush the final bytes. Both consume the connection.

See `connection_tests.blood` for a complete in-memory exchange with a
temporary authority, distinct name and issuer failures, and record I/O.
No network access or stored credentials are required.

## Default package scope

`Policy` defaults to `.Tls13`. `.Tls12And13` allows the same TLS 1.3
handshake; `.Tls12` fails locally with `.NoCommonVersion` before any bytes
are sent. There is no TLS 1.2 engine. This API provides server authentication
only. It has no QUIC transport, client certificates, session resumption,
early data, online revocation checking, alternate providers or built-in
socket driver. The provider's certificate and algorithm coverage applies.
