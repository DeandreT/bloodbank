# Offline stream qualification

`streamlab` is an opt-in Blood 0.0.26 test package. It resolves
`tunica.native` by workspace member name and grants `allow_ffi: true` in
`test_deps`. Tests provide `tunica.native.Provider` and a private fixture
service. Both packages declare `caps: []`. Their native code runs with the
process's privileges. Use a controlled Linux environment with C11, the
Blood 0.0.26 toolchain and matching OpenSSL 4 headers and libraries already
available. No network access, downloads, external certificates or persisted
identities are needed.

## Stage an isolated workspace

Start in the directory containing the sibling `native/` and `streamlab/`
directories. Set `STAGE` to an unused absolute directory on approved working
storage outside any Blood project. The workspace owns the toolchain pin;
remove the standalone member pin only in the staged copy.

```sh
set -eu
: "${STAGE:?choose a fresh absolute workspace directory}"
mkdir "$STAGE"
mkdir "$STAGE/native" "$STAGE/streamlab"
cp native/stream.blood native/stream.c native/stream.h "$STAGE/native/"
sed '/^    toolchain: "0.0.26"$/d' native/package.blood > "$STAGE/native/package.blood"
cp streamlab/package.blood streamlab/lab.c streamlab/stream_tests.blood "$STAGE/streamlab/"
cat > "$STAGE/workspace.blood" <<'EOF'
Workspace {
    toolchain: "0.0.26"
    members: ["native", "streamlab"]
}
EOF
cd "$STAGE"
export BLOOD_OFFLINE=1
export BLOOD_TOOLCHAIN_AUTO=0
blood test streamlab/stream_tests.blood --engine native
blood check
blood lint
```

Keep the workspace manifest outside the distribution. A standalone consumer
needs only `native/` and its unchanged manifest. It links `stream.c` and has
no fixture grants. No external package resolution or Git revision is required
by this workspace.

## What the checks cover

The paired connection checks fragment transport data into 97-byte chunks.
Each direction retains its own unaccepted suffix. The pump stops when
neither direction can move. A full input BIO deliberately forces a retained
fragment while the sender retries a large write. Closure checks cover
ordinary, simultaneous and already-buffered alerts. Cancellation and fatal
paths release every connection.

Server-only cases cover exact TLS 1.2 and 1.3, mixed bounds, two separately
selected DNS identities, an IP reference without SNI, wrong names, unrelated
issuers and certificate purpose. They check ALPN omission, conflict and
mandatory selection. A credential-free client must fail on a mutual listener.

Ordered ALPN cases check the server's preference on both endpoints before
exchanging application records in each direction. They cover a single-token
peer, optional omission, fatal disjoint offers and UTF-8 byte limits,
including an offer of exactly 4,096 encoded bytes.

The public pump drives an independent server with alternating 37- and
151-byte write limits. It checks stalled writes, excess acknowledgements,
overlapping submissions, the complete binary response and authenticated
closure. Separate cases exercise abrupt EOF and cancellation with a retained
ciphertext suffix.

The independent peer in `lab.c` has its own TLS context, separate memory
BIOs, verification parameters, ALPN selection, application exchange and
shutdown. It calls `SSL_connect` or `SSL_accept` and shares no connection
state or transport loop with the library. Each role runs at TLS 1.2 and
TLS 1.3. Both sides check a 12,001-byte binary exchange, including zero
bytes. Against a server requiring `ink1`, the independent client offers
`ink2, ink1` or `ink2, ink3`. Both endpoints check `ink1` before handling
the payload. Disjoint offers and missing required ALPN leave both receive
buffers empty and deliver a `no_application_protocol` alert to the client.
An empty mandatory token fails locally during configuration. Omission
checks require a typed rejection and delivery of the fatal
alert to the peer. All identities use ephemeral OpenSSL keys and an
in-memory synthetic authority. These checks exercise one provider and
do not establish production assurance.

MIT licensed.
