# tunica.quic

An optional native QUIC v1 connection for callers that own packet delivery and time. The library opens no sockets. It uses ngtcp2 for transport and its OpenSSL adapter for TLS 1.3. This experimental source has not been qualified for production.

## Requirements

Blood 0.0.26, Linux x86-64, C11, ngtcp2 1.26.0 with its `ngtcp2_crypto_ossl` backend, and OpenSSL 4.1.1. Development headers, linker names `ngtcp2_crypto_ossl`, `ngtcp2`, `ssl`, `crypto` and compatible runtime libraries must be available. This folder is its own package. A consumer must explicitly allow FFI on `tunica.quic` and provide `tunica.quic.Native` at its application or test root. There are no Blood host capabilities or exported callbacks. Native code runs with process privileges; providers use their own randomness, configuration and certificate validity clock.

## Identities and policy

- Supply one explicit DER trust anchor and a nonempty DNS name or IP address to `client`. Use `client_with_identity` to offer a client certificate when requested. DNS references use SNI; IP references check IP subject alternative names. Supply just the ASCII host name or address.
- Create an `Identity` by moving in a directly issued DER leaf and matching unencrypted DER private key. Its linear owner can be reused while constructing connections. Arrange `defer Identity.dispose(move local)` immediately; disposal wipes the owned key bytes. Each connection retains its own provider state.
- The accepting side chooses `ClientAuth.ServerOnly`, `Require(root)` for a trusted client certificate, or `Named` for a trusted certificate matching a specific name or IP. Only `Named` constrains which identity the issuer may authenticate. Application authorization remains the caller's responsibility.
- Set `Settings.protocol` to one nonempty ALPN value of at most 255 bytes. Both parties must negotiate that exact value. Early application data and session reuse are disabled. The client waits for handshake confirmation, including when the server might reject its identity. `established()` returns the protocol and whether this endpoint authenticated its peer.

## Drive a connection

1. Set `deadline_ns` to an absolute handshake deadline after `now_ns`. Supply nondecreasing monotonic nanoseconds up to `2^63 - 1`. Create the client and call `packet(now_ns)`. Pass the first complete Initial to `accept` once. Defer `Connection.dispose(move connection)` for every successful creation, including on cancellation or failure.
2. Route each nonempty output to the opposite endpoint's `receive`. Preserve packet boundaries. Call `packet` until empty after receiving or advancing time. Schedule the absolute `expiry()` when present, call `tick` when due, then drain output again. An empty output means wait for input or time. The fixed logical path requires a separate, stable packet association per connection.
3. After establishment, `open` a bidirectional or unidirectional stream. A `StreamId` only works on the connection that produced it. Reply using the receiving side's event ID. For `send`, forward even a control-only packet; remove only `accepted` bytes. Retry the suffix with the same finish intent until `complete`, including an empty FIN if needed. A blocked stream needs progress or credit. `datagram` reports whole-message acceptance, never delivery. `Unsupported` means the peer did not enable datagrams.
4. Drain `next()` for owned stream chunks with offset and FIN, stream resets, or datagrams. When done, send the packet from `close`, then dispose. A received close surfaces as `Closed`. Fatal provider, handshake, transport, queue exhaustion and timeout errors stop the connection; `established()` also reports a terminal failure. Dispose immediately on fatal errors; no error packet is generated automatically.

## Server admission

`accept` can fail with `RetryRequired` when ngtcp2 requests stateless Retry on its first read. For example, a later Initial can arrive before the start of the client's handshake. The provisional connection has already been destroyed. Do not replay the packet, relax client authentication or treat the address as verified.

The caller owns source address validation and anti-amplification policy. This fixed-path API cannot issue Retry packets, mint or validate tokens, or restore the original connection ID after Retry. If validation is required, use a listener that supports the full Retry exchange or discard the datagram. Certificate authentication alone does not validate the network address.

An early timer can release another datagram from the same flight. Keep driving the client's timers and draining output even when the entire flight is lost. The transport schedules retransmission.

## Bounds

The profile sends up to 1,200 bytes per packet and accepts up to 1,500. Each side initially permits four streams of each direction class. Stream counts are not replenished. Initial byte credit is 16 KiB per stream direction and `Settings.receive_window` per connection (1–262,144 bytes, default 262,144).

Drain `next()` during a transfer, before waiting for FIN. For each delivered stream payload, including bytes accompanying FIN, the adapter calls `ngtcp2_conn_extend_max_stream_offset` and `ngtcp2_conn_extend_max_offset` once with the payload length. Queued bytes consume credit until delivered. After draining events, drain `packet()` on the receiver and return those packets to the sender. This lets ngtcp2 advertise new credit. On `Blocked` or zero progress, drive both endpoints and enforce an application deadline. A peer can withhold credit.

`Limit` rejects oversized submissions (16 KiB per stream call, 1,000 bytes per datagram, also subject to peer limits). `StorageExhausted` is terminal: dispose the connection. It occurs if the complete proposed stream slice cannot fit in the remaining 256 KiB lifetime send arena, or the receive queue would exceed 128 events or 256 KiB of payload. Only accepted stream bytes occupy the arena permanently. Retaining them through disposal keeps retransmission addresses stable; ACKs do not free space. These bounds exclude provider allocations and buffers already handed to the caller.

Idle timeout is 30 seconds. Certificate, key and root inputs are individually limited to 64 KiB. No migration, listener, address validation service, resumption, intermediate chain loading, or socket driver is included.

## Stage the standalone native tests

Start in `quic/` with `STAGE` set to the absolute path of an empty directory outside any Blood project. Use an installed Blood 0.0.26 toolchain, matching standard library, Clang 16+ and the providers above. The isolated workspace pins the toolchain, so omit the standalone pin in its staged member. The check package resolves `tunica.quic` by workspace member name.

```bash
set -eu
: "${STAGE:?set STAGE to an empty absolute staging directory}"
mkdir "$STAGE/quic" "$STAGE/checks"
cp connection.blood native.blood transport.c README.md "$STAGE/quic/"
sed '/^    toolchain: "0.0.26"$/d' package.blood > "$STAGE/quic/package.blood"
cp checks/package.blood checks/connection_tests.blood checks/fixture.c "$STAGE/checks/"
cp checks/workspace.blood.in "$STAGE/workspace.blood"
cd "$STAGE"
unset BLOOD_TOOLCHAIN
export BLOOD_OFFLINE=1
export BLOOD_TOOLCHAIN_AUTO=0
blood pkg lock --offline
blood check
blood test --engine native checks/connection_tests.blood
```

For standalone use, keep the original `quic/package.blood` and select only the library sources. The separate `quic_checks` member allows the dependency's FFI and authorizes only `tq_fixture` locally. The checks use the public API and fresh in-memory identities. The bidirectional transfer uses a 24 KiB connection window and a 16 KiB stream window, with a maximum of 2,048 pump rounds per direction. A separate check fills the send arena and verifies that a subsequent write on another stream stops the connection.
