# Bloodbank

Bloodbank is a collection of experimental libraries for Blood 0.0.27.
Choose each package independently. The cryptography and TLS implementations are
unaudited and unsuitable for production.

[Web and networking](#web-and-networking) · [Data formats](#data-formats) · [Bytes](#bytes) · [Workflows](#workflows) · [Applications](#applications) · [System I/O](#system-io) · [Diagnostics](#diagnostics) · [Native providers](#native-providers)

## Add a dependency

Use this repository as a Git dependency. Set `Dep.name` to the lowercase
library name and `.Git.path` to the Git path from the repository root.
For Tetramer, the `blood pkg add` options are `--name tetramer --path libraries/tetramer/lib`.
With a Git URL, also pass `--rev` followed by the full 40-character commit ID.

Check the linked guide for required capabilities, FFI and callbacks, even
if you use only one function. Set direct permissions on `Dep` and keep
capabilities within your application’s limits. Blood ignores fetched grants.
Put required transitive grants in standalone `package.blood` or `workspace.blood`,
starting each `Grant.via` at a direct dependency. Set `Grant.source` to
`.Blood` for official packages or `.Git` with the matching URL and package
path for Git dependencies. See `blood guide packages`.
Run `blood pkg lock` and review `package.lock`.

## Web and networking

| Library | Use it to | Git path |
| --- | --- | --- |
| [Afferent](libraries/afferent/README.md) | Route HTTP requests and dispatch streaming HTTP/2 uploads. | `libraries/afferent` |
| [Efferent](libraries/efferent/README.md) | Send HTTPS requests and consume responses. | `libraries/efferent` |
| [Porta](libraries/porta/README.md) | Parse, edit and serialize absolute URLs. | `libraries/porta` |
| [Tunica](libraries/tunica/README.md) | Drive TLS 1.3 connections over your own byte buffers. | `libraries/tunica` |

## Data formats

| Library | Use it to | Git path |
| --- | --- | --- |
| [Bloodwood](libraries/bloodwood/README.md) | Read XML into an immutable tree. | `libraries/bloodwood` |
| [Citrate](libraries/citrate/README.md) | Read, edit and write JSON. | `libraries/citrate` |
| [forma.xml](libraries/forma/xml/README.md) | Read and write XML events using the official XML scanner. | `libraries/forma/xml` |
| [Ligature](libraries/ligature/README.md) | Read XML events and write XML documents. | `libraries/ligature` |
| [Serotype](libraries/serotype/README.md) | Define how to serialize a type across formats. | `libraries/serotype` |

## Bytes

| Library | Use it to | Git path |
| --- | --- | --- |
| [Aliquot](libraries/aliquot/README.md) | Build binary records and read fields across segments. | `libraries/aliquot` |
| [Antigen](libraries/antigen/README.md) | Work with 128-bit UUIDs from RFC 9562. | `libraries/antigen` |
| [Capillary](libraries/capillary/README.md) | Collect or relay bounded body chunks and track accepted bytes. | `libraries/capillary` |
| [Crossmatch](libraries/crossmatch/README.md) | Hash a message all at once or in chunks. | `libraries/crossmatch` |
| [Globin](libraries/globin/README.md) | Encode and decode Base64 text. | `libraries/globin` |
| [Hematocrit](libraries/hematocrit/README.md) | Compress and decompress DEFLATE, zlib and gzip data. | `libraries/hematocrit` |
| [Tetramer](libraries/tetramer/README.md) | Convert bytes to and from hexadecimal text. | `libraries/tetramer/lib` |
| [Vesicle](libraries/vesicle/README.md) | Inspect a bounded newc archive and locate its trailer. | `libraries/vesicle` |

The [Unpack example](examples/unpack/README.md) decodes hexadecimal data across
two gzip members and replaces a file only after both trailers and the final
byte pair pass validation.

## Workflows

| Library | Use it to | Git path |
| --- | --- | --- |
| [Apheresis](libraries/apheresis/README.md) | Find the first eligible queue entry and recheck it before use. | `libraries/apheresis` |
| [Chimerism](libraries/chimerism/README.md) | Find every partial write boundary consistent with the observed bytes. | `libraries/chimerism` |
| [Leukogram](libraries/leukogram/README.md) | Merge ordered test selections and match results by name. | `libraries/leukogram` |
| [Pulsus](libraries/pulsus/README.md) | Track heartbeat and publication progress independently. | `libraries/pulsus` |
| [Rouleaux](libraries/rouleaux/README.md) | Keep retries in order while other groups continue working. | `libraries/rouleaux` |
| [Serum](libraries/serum/README.md) | Preserve message correlation and validate RPC controls before delivery. | `libraries/serum` |

## Applications

| Library | Use it to | Git path |
| --- | --- | --- |
| [Carmine](libraries/carmine/README.md) | Run a UI model without a window, on a supported desktop or with a browser host you supply. | `libraries/carmine` |
| [Graft](libraries/graft/README.md) | Compose lazy streams and bounded queues. | `libraries/graft` |
| [Hilum](libraries/hilum/README.md) | Parse command-line arguments. | `libraries/hilum` |
| [Paneo](libraries/paneo/README.md) | Track UI state, lay out elements and route input across windows. | `libraries/paneo` |
| [paneo.app](libraries/paneo/app/README.md) | Host a UI model on a desktop, in a browser or in a windowless session. | `libraries/paneo/app` |
| [Perfusion](libraries/perfusion/README.md) | Coordinate tasks, deadlines, channels and streaming I/O. | `libraries/perfusion` |

## System I/O

| Library | Use it to | Git path |
| --- | --- | --- |
| [Cannula](libraries/cannula/README.md) | Work with files, pipes and sockets on Linux x86-64 (LP64) with GNU userspace and C11. | `libraries/cannula` |
| [Intima](libraries/intima/README.md) | Manage file descriptors, sockets and processes on 64-bit Linux and macOS with C11. CPU affinity and no-replace rename require Linux. | `libraries/intima` |
| [Styptic](libraries/styptic/README.md) | Create temporary files, directories and scratch buffers. | `libraries/styptic` |

## Diagnostics

| Library | Use it to | Git path |
| --- | --- | --- |
| [Auscult](libraries/auscult/README.md) | Filter log events and spans for human-readable or JSON output. | `libraries/auscult` |
| [Bloodfilm](libraries/bloodfilm/README.md) | Add context to error reports while retaining the cause. | `libraries/bloodfilm` |
| [Pathotype](libraries/pathotype/README.md) | Define typed failures and derive their messages. | `libraries/pathotype` |
| [Venogram](libraries/venogram/README.md) | Record structured events and the lifetimes of related operations. | `libraries/venogram` |

## Native providers

These optional Linux packages require C11 and explicit FFI permission. Native
code runs with process privileges. Use the full package name and path below.
See each guide for build requirements and `blood guide ffi` for permissions.

| Package | Use it to | Git path |
| --- | --- | --- |
| [crossmatch.provider](libraries/crossmatch/provider/README.md) | Hash bytes with OpenSSL 3 or newer through EVP. | `libraries/crossmatch/provider` |
| [paneo.app.glx](libraries/paneo/app/glx/README.md) | Open an X11 display with GLX and Cairo on Linux x86-64. | `libraries/paneo/app/glx` |
| [tunica.native](libraries/tunica/native/README.md) | Run stream TLS with OpenSSL 4. | `libraries/tunica/native` |
| [tunica.quic](libraries/tunica/quic/README.md) | Drive QUIC v1 on Linux x86-64 with ngtcp2 1.26.0, its `ngtcp2_crypto_ossl` adapter and OpenSSL 4.1.1. You supply packet delivery and time. | `libraries/tunica/quic` |

## Contributing

Start in the package you want to change. Tetramer’s `lib/` and `demo/` share
[a workspace](libraries/tetramer/workspace.blood). For Carmine’s counter example
and Tunica’s native test fixtures, follow the library guides to set up separate
workspaces. Keep demos and fixtures out of application dependencies.

See [Contributing](CONTRIBUTING.md) to report a problem or propose a change.
