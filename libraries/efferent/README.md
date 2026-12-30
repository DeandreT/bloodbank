# Efferent

Efferent is a Blood 0.0.27 HTTPS client. Build a request, choose a response
consumer and provide `http.Client` and `std.sys.Clock` at the call site.
The same code runs against a live connection pool or an isolated responder.

**Experimental:** Blood's TLS implementation is unaudited. Use synthetic data
and keep this client out of production.

## Install in a new standalone application

In your application’s `package.blood`, pin `toolchain` to `0.0.27` and
add three direct dependencies:

- `efferent` from `https://github.com/DeandreT/bloodbank.git` using `.Git`,
  with `path` set to `libraries/efferent`. Pin `rev` to a full commit SHA
  whose Efferent manifest targets Blood 0.0.27.
- `http` and `tls` from `.Blood`.

Give the application, `efferent` and `http` the same six permissions:
`.Clock`, `.Fs`, `.Net`, `.Process`, `.Random` and `.Scheduler`.
Give `tls` only `.Fs`. Put these grants in the application root:

```blood
grants: [
    Grant { via: ["http", "schedule"], source: .Blood, caps: [.Clock] }
    Grant { via: ["http", "tls.io"], source: .Blood, caps: [.Fs, .Net] }
]
```

The direct `tls` dependency replaces the `http` → `tls` grant. For live
requests, provide `tls.Tls` once around the entire session so connections
share the same provider. The examples use the unaudited `tls.Unaudited`
backend. Stub requests need only `http.Client` and `std.sys.Clock`.

Run `blood pkg lock` in the application directory. Review and commit
the application’s `package.lock`. Run `blood pkg fetch` to cache the
dependencies, then `blood check` to initialize the compiler store.
Use `blood check --frozen --read-only-store` to verify the same revision
without downloading packages or changing the store.

## Make an offline request

```blood
namespace example

test "read the error body" {
    provide { std.sys.Clock.Fixed, http.Client.Stub(http.ClientStubConfig.empty()) } {
        http.ClientStubCtrl.on_get("/items/42", 404, "unknown item")
        let client = efferent.Client.new(efferent.Policy { redirects: 0 })
        let request = client.get("https://catalog.invalid/items")?
        let response = request.with_segment("42")?.with_query("view", "short").send()?
        assert response.head.status == 404
        assert response.text()? == "unknown item"
        assert (try response.head.error_for_status()).is_err()
    }
}
```

`send` returns a bounded `Response`. A 4xx or 5xx becomes `Error.Status`
only on `head.error_for_status()`. Inspect `head.headers.get_all("Set-Cookie")`
for repeated fields. `head.url`, `head.method` and `head.redirects` describe
the final request. Treat URLs, headers and bodies as sensitive. Efferent's
typed errors omit their contents.

## Call a local responder

`loopback` accepts only literal `http://127.0.0.1` and `http://[::1]`
authorities, optionally followed by a nonzero decimal service number. It
returns a `Loopback` value with no live send method. The supplied responder
runs once, without DNS, connection setup, client default headers, retries or
redirect handling. It receives the built `http.ClientRequest` and returns
an owned `LocalReply`. The client still enforces its byte limits.

```blood
namespace example

@derive(std.Json)
pub struct Sample { pub count: u64 }

test "inspect a local redirect" {
    let client = efferent.Client.new(efferent.Policy { redirects: 0 })
    let local = client.loopback(.Post, "http://127.0.0.1:8080/items")?
    let fields = http.ClientHeaders.new()
    fields.set("Location", "/queue?entry=1")?
    let response = local.with_json(Sample { count: 2 })?.send { request =>
        if request.method == .Post {
            .Ok(efferent.LocalReply { status: 302, headers: fields.clone() })
        } else { .Err(efferent.Error.Transport) }
    }?
    assert response.head.status == 302
    assert response.head.headers.get("location") == .Some("/queue?entry=1")
}
```

## Supply the live services

```blood
namespace example

@derive(std.Json)
pub struct Receipt { pub accepted: bool }

pub fn submit(url: str, token: str, count: u64) -> Receipt
    needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    let client = efferent.Client.new()
    let request = client.post(url)?.with_bearer(token)?.with_json(count)?
    let response = request.send()?
    response.head.error_for_status()?
    response.json()?
}
```

At the program root, call `submit` inside `provide { tls.Unaudited, http.Client.Host } { ... }`.
This supplies the system clock, DNS, tasks, system trust roots and the live
HTTP/1.1 pool. Keep the scope open across calls for connection reuse. With
those lower-level services already available, `request.send_live()` creates
an isolated pool. `send()` waits for the response. For bounded concurrency,
use `efferent.send_all(requests, 4)` under the same provider; it clones the
requests and returns one `Result` per input in order. Each body has its own
limit, so size the batch for the total retained data.

### Await and cancel individual requests

Keep one `http.Client` provider around the scope. Each `fork` owns its task
handle, and each request borrows its own `std.tasks.CancelSource`. Join in the
order your application needs. Sending a cancellation signal leaves the other
requests and the shared provider available.

```blood
namespace example

pub fn read_pair(client: efferent.Client, first: str, second: str)
    -> (Result<efferent.Response, efferent.Error>, Result<efferent.Response, efferent.Error>)
    needs { http.Client, std.sys.Clock, std.tasks.Tasks } {
    let a = std.tasks.CancelSource.new()
    defer a.close()
    let b = std.tasks.CancelSource.new()
    defer b.close()
    scope {
        let left = fork { client.get(first)?.send_until(a)? }
        let right = fork { client.get(second)?.send_until(b)? }
        let answer = std.tasks.Task.join(move right)
        if answer.is_err() { a.cancel() }
        (std.tasks.Task.join(move left), move answer)
    }
}
```

`send_until` and `stream_until` observe cancellation before opening each hop,
after opening, between reads and after each callback. The provider retains
control during an outstanding read, open or retry delay. Set timeouts for
those waits. Use the request's cancellation source for independent control;
`Task.cancel` signals its enclosing scope.

## Choose a body

`client.request(.Put, url)` accepts an `http.Method`. `get` and `post` are
shortcuts. `with_header` replaces all matching fields; `with_added_header`
appends. `with_default` binds client headers to one origin. Use `with_basic`
or `with_bearer` for individual requests. Set an explicit content type after
choosing the body if you need to override its default.

- `with_text`, `with_bytes`, `with_json` and `with_form` choose the encoding.
  Forms accept a slice of `std.url.Param`, including duplicate keys.
- `with_segment` escapes one path component and rejects empty or dot segments.
  `with_query` appends an encoded field while preserving existing pairs.
- `with_stream` pulls owned chunks until `None` and buffers the body before
  transmission. For incremental uploads use `write_h1` or `upload_h2`. The default
  upload and response limits are each 16 MiB.

```blood
namespace example

pub fn upload(url: str, boundary: str, next: () -> Option<Vec<u8>>)
    -> efferent.Response needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    let part = efferent.Part { name: "scan", filename: .Some("scan.bin") }
    let form = efferent.Multipart.new(boundary)?.with_stream(part, next)?
    let request = efferent.Client.new().post(url)?.with_multipart(move form)?
    request.send()?
}
```

Supply a fresh boundary of 1–70 ASCII letters, digits, `_` or `-`. The
encoder checks for delimiter collisions across chunk boundaries. Its byte
limit includes MIME headers and framing. Use `with_part` for an existing slice.

### Stream several files in order

Start with `Multipart.files(first)`. Append fixed fields with `with_part`
and more file sources with `with_file`. Names may repeat. The producer gets
the zero-based **file** index and the maximum bytes for this pull. Fixed
fields do not advance the index. Set `done` on each file's last chunk;
an empty final chunk is valid.

```blood
namespace example

pub fn pair(boundary: str) -> efferent.Files fails { efferent.Error } {
    let file = efferent.Part { name: "sample", filename: .Some("reading.bin") }
    let label = efferent.Part { name: "stage", media: "text/plain" }
    efferent.Multipart.new(boundary)?.files(file)?.with_part(label, b"after")?.with_file(file)?
}

pub fn send_pair(move request: efferent.Request, move stream: http.TlsStream, move files: efferent.Files,
    next: (u64, u64) -> Result<efferent.Chunk, efferent.Error>)
    -> efferent.Exchange needs { http.Tls, std.sys.Clock } fails { efferent.Error } {
    request.exchange_files(move stream, move files, true, next) { _head, _bytes => true }?
}
```

`exchange_files` consumes the authenticated HTTP/1.1 stream. The boolean
enables `100-continue`. For in-process exchanges use
`local.exchange_files(move files, true, next, io, consume)` with a clock.
For HTTP/2 use `request.upload_files_h2(move files, next, consume)`.
Each pull waits for the previous HTTP/1.1 write or available HTTP/2 credit
and requests at most 16 KiB. The encoder buffers fixed fields and framing,
reserving their space against both the form and request limits. File data
shares the remaining allowance. Return `.Err(efferent.Error.Cancelled)` to
stop. Cancellation or failure can leave a partial upload; the sender never
replays it or opens another file after that point.

## Write a chunked HTTP/1.1 request

`Request.write_h1` borrows an established `http.TlsStream`. Supply a fresh
verified connection to the exact HTTPS origin, including its service number.
The TLS service exposes the verified hostname and ALPN. Efferent checks both;
the caller is responsible for the destination number and address policy.
Read the reply on that same stream and close it, including on failure.
This operation writes a single request with `Connection: close`. It never
retries, follows a redirect or sends a second request.

```blood
namespace example

pub fn write_sample(url: str, stream: http.TlsStream, boundary: str,
    next: u64 -> Result<efferent.Chunk, efferent.Error>)
    needs { http.Tls, std.sys.Clock } fails { efferent.Error } {
    let request = efferent.Client.new().post(url)?
    let part = efferent.Part { name: "sample", filename: .Some("data.bin") }
    let upload = efferent.Multipart.new(boundary)?.stream_part(part)?
    request.write_h1(stream, move upload, next)?
}
```

`Upload.raw(media)` works here too. The producer gets at most 16 KiB per
pull. Each chunk drains before the next pull. Return `done: true` on the
last piece. A source or write failure stops the upload without a terminating
chunk. Avoid `Expect` and previously attached bodies on this path.

`Loopback.write_h1(move upload, next, write)` feeds the same encoder to an
in-process consumer. Its `write` callback receives the request head, framed
chunks and final terminator separately. Return `.Ok(())` to acknowledge each
write, or `.Err(efferent.Error.Cancelled)` to stop. The ordinary `http.Client`
service accepts complete request bodies only, so `send` keeps its existing
buffered upload behavior.

### Read the reply while uploading

`request.exchange_h1(move stream, move upload, next, consume)` takes ownership
of a fresh authenticated `http.TlsStream` for that exact origin. It applies
the same hostname and ALPN checks as `write_h1`, probes for a reply after
each flushed write and closes the stream on every exit. The configured total
timeout covers the exchange. A completed final head stops any remaining
upload, including on a redirect. There is no replay or redirect follow-up.
The response consumer borrows `(Head, [u8])` and returns `false` to cancel.
On completion, `Exchange` contains the final `head`, decoded byte count
`received` and separate `trailers`.

The local version accepts an in-process handler in place of the TLS stream:

```blood
namespace example

test "local early response" {
    let client = efferent.Client.new(efferent.Policy { redirects: 0 })
    let local = client.loopback(.Post, "http://127.0.0.1:8080/data")?
    let upload = efferent.Upload.raw("application/octet-stream")?
    let reply = local.exchange_h1(move upload, { _ask =>
        .Ok(efferent.Chunk { data: [0, 255], done: true })
    }, { phase, _bytes =>
        if phase == .Write {
            .Ok(.Some(std.bytes.of_str("HTTP/1.1 302 Found\r\nLocation: /later\r\nContent-Length: 0\r\n\r\n")))
        } else { .Err(efferent.Error.Transport) }
    }) { _head, _bytes => true }?
    assert reply.head.status == 302
    assert reply.head.headers.get("Location") == .Some("/later")
}
```

For `.Write`, acknowledge all bytes with `.Ok(.None)` or include an immediate
reply fragment in `.Ok(.Some(bytes))`. `.Headers` and `.Body` request another
fragment. An empty vector denotes EOF. A partial response head must complete
before the next producer pull. Each fragment is limited to 16 KiB, each head
to 64 KiB, and up to eight interim responses are accepted. The body limit
applies across fragments. Sized and chunked bodies must finish explicitly;
close-delimited bodies require EOF. Malformed framing, a truncated stream
or a rejected trailer fails the exchange, even after partial delivery.
The local handler performs no network I/O and controls its own timing.

### Wait for upload consent

For a one-shot producer, use `request.exchange_h1_continue(move stream,
move upload, next, consume)` or `local.exchange_h1_continue(move upload,
next, io, consume)`. Both add `Expect: 100-continue` and withhold every body
frame, including multipart prefixes, until a complete HTTP/1.1 100 arrives.
Leave `Expect` unset when building the request. A 103 does not release the
producer. A final reply during the wait ends the upload and returns the
response normally. Ordinary `exchange_h1` still starts sending immediately.

The wait starts before the request head is written. It uses `headers_ms`
(30 seconds when zero), capped by the total deadline. Fragments and interim
responses never restart it. All interim and final heads together may use
64 KiB. Silence returns `Error.Timeout` and premature EOF returns
`Error.Transport`; neither sends the body. After consent, normal upload
and reply timeouts apply.

The local method needs `std.sys.Clock`. On a `.Headers` read during the
wait, `.Ok(.None)` signals timeout and an empty byte vector signals EOF.
The clock is checked around callbacks; a callback must return for the
deadline to take effect.

```blood
namespace example

test "refusal leaves the producer untouched" {
    provide { std.sys.Clock.Fixed } {
        let local = efferent.Client.new().loopback(.Post, "http://127.0.0.1/upload")?
        let upload = efferent.Upload.raw("text/plain")?
        let reply = local.exchange_h1_continue(move upload, { _ask =>
            .Err(efferent.Error.Cancelled)
        }, { phase, _frame =>
            if phase == .Write { .Ok(.None) }
            else { .Ok(.Some(std.bytes.of_str("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n"))) }
        }) { _head, _bytes => false }?
        assert reply.head.status == 403
    }
}
```

## Require HTTP/2

`request.send_h2()` buffers a response. `request.stream_h2` accepts the same
consumer as `stream`. Both send an existing request body. For an incremental
upload, call `upload_h2` with `Upload.raw(media)` or a multipart form ending
in `stream_part`. The latter can include fixed parts before its streamed part.

```blood
namespace example

pub fn send_sample(url: str, boundary: str, sample: [u8]) -> efferent.Head
    needs { std.sys.Net, std.sys.Poll, std.sys.Clock, std.sys.Random, std.sys.TlsRoots, http.HostLookup, tls.Tls }
    fails { efferent.Error } {
    let request = efferent.Client.new().post(url)?
    let part = efferent.Part { name: "sample", filename: .Some("sample.bin") }
    let body = efferent.Multipart.new(boundary)?.stream_part(part)?
    let at: u64 = 0
    request.upload_h2(move body, { ask =>
        let stop = at + std.num.min(ask, sample.len() - at)
        let data: Vec<u8> = []
        data.push_bytes(sample[at..stop])
        at = stop
        .Ok(efferent.Chunk { data, done: at == sample.len() })
    }) { _head, _bytes => true }?
}
```

The root can supply these services with `provide { tls.Unaudited, http.Client.Host }`.
Each call dials one HTTPS origin with system roots, refuses private addresses
and requires ALPN `h2`. Negotiation failure ends the call. This path makes
one attempt on one connection and exposes redirects directly, regardless
of the buffered client's retry and redirect settings. Do not combine
`upload_h2` with a preexisting body.

`upload_h2` asks for at most 16 KiB per pull, limited by the smaller of
the known stream and connection credits. Both start at 65,535 bytes.
The first pull can precede processing the peer's SETTINGS.

Efferent flushes each piece before pulling again. A flush does not confirm
peer receipt. After an informational response such as 103, if the upload
has credit, Efferent flushes queued control frames under the normal deadline
and checks buffered HTTP/2 input once before pulling again. A complete
terminal 413 there stops the upload without another producer call. If the
input is empty or the frame is incomplete, Efferent can use available
credit without waiting for more input.

Credit alone can still trigger a pull before Efferent reads a final reply
from the network. Once Efferent reads a 413 it stops pulling. It never
replays earlier chunks.

Return `Chunk { data, done: true }` on the last call, including an empty
final chunk for an empty source. Return `.Err(efferent.Error.Cancelled)`
to abort. A nonfinal empty chunk is an error. Efferent returns response
credit after the consumer accepts the bytes. Fixed parts and
framing count toward both the form limit and the request upload limit.
An error during streaming can leave the peer with a partial upload.

### Preserve a caller-defined producer error

To preserve an upload producer's own error type `E`, use
`Request.try_exchange_h1`, `Request.try_upload_h2`, `Loopback.try_exchange_h1`,
`Request.try_write_h1` or `Loopback.try_write_h1`. For `Expect: 100-continue`,
use `Request.try_exchange_h1_continue` or `Loopback.try_exchange_h1_continue`.
Both wait for `100 Continue` before the first pull. A final response before
consent skips the producer entirely. Each method accepts
`next: u64 -> Result<efferent.Chunk, E> from {}` and returns
`Result<_, efferent.UploadError<E>>`:

- `.Err(.Producer(err))` preserves the exact owned value returned by `next`,
  including non-`Copy` fields.
- `.Err(.Client(err))` reports transport, TLS, timeout, cancellation, framing
  and chunk-contract failures, even when `E` happens to be `efferent.Error`.

```blood
namespace example

pub enum SourceError {
    ReadFailed { offset: u64, detail: str },
}

pub fn upload_checked(move request: efferent.Request, move body: efferent.Upload)
    -> Result<efferent.Head, efferent.UploadError<SourceError>>
    needs { std.sys.Net, std.sys.Poll, std.sys.Clock, std.sys.Random, std.sys.TlsRoots, http.HostLookup, tls.Tls } {
    request.try_upload_h2<SourceError>(move body, { _ask =>
        .Err(SourceError.ReadFailed { offset: 0, detail: "corrupt block" })
    }) { _head, _bytes => true }
}
```

These methods preserve the same wire framing, early-response cutoff, stream
cleanup and no-replay rules as their untyped counterparts.
An HTTP/1.1 producer failure aborts without a terminating chunk and closes
an owned `http.TlsStream`. On HTTP/2, Efferent attempts a reset before
closing the connection. Both `Upload.raw` and `Multipart.stream_part` work here.

## Stream the response

```blood
namespace example

pub fn count_bytes(url: str) -> u64
    needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    let request = efferent.Client.new().get(url)?
    let count: u64 = 0
    let head = request.stream { _head, bytes =>
        count += bytes.len()
        true
    }?
    head.error_for_status()?
    count
}
```

The callback borrows each nonempty chunk of the final response. Returning
`false` closes the stream and yields `Error.Cancelled`. A later read failure
can follow already delivered chunks. An empty response invokes no callback.
For buffered responses, `text` handles UTF-8, UTF-16LE/BE and Latin-1;
a Unicode byte order mark takes precedence. Malformed or unsupported text
fails with `Error.Decode`. `json` expects UTF-8.

Use `response.text_lossy()` for display. It honors Unicode byte order marks,
replaces malformed UTF-8 and UTF-16 with U+FFFD and maps web Latin-1 and
ASCII labels to Windows-1252. Unknown labels use UTF-8. This option leaves
`text()` and `json()` strict.

## Keep cookies for one origin

`CookieStore` lives in caller-owned memory. Supply a fresh private map key
at creation and Unix seconds at each observation and lookup. Process each response
before preparing the next request. Use a separate store for each origin.

```blood
namespace example

pub fn prepare(key: std.crypto.SipKey, head: efferent.Head, now: i64)
    -> efferent.Request fails { efferent.Error } {
    let store = efferent.CookieStore.new("https://pine.invalid", key)?
    let report = store.observe(head.url, head.headers, now)?
    if report.rejected != 0 { fail .Header }
    let request = efferent.Client.new().get("https://pine.invalid/notes")?
    request.with_cookies(store, now)?
}
```

`observe` processes repeated Set-Cookie fields in order. Applied counts
include replacements and deletions. Rejected fields are skipped individually.
`header` returns an optional Cookie value, longest path first and then by
creation order. `clear` removes all entries. Max-Age overrides Expires.
Access uses the supplied time; use nondecreasing timestamps.

The scheme, canonical host and effective port must match. An explicit
Domain must equal that hostname, optionally with one leading dot. Parent
domains, duplicate Domain attributes and Partitioned cookies are rejected.
Secure cookies require HTTPS. HTTP URLs are accepted only for in-memory
cookie operations. No browser state, persistence or SameSite request
context is provided. Use the store only within one trusted site context.

Capacity defaults to 32 entries and accepts 1–64. The HTTP jar handles
eviction. Use ASCII fields up to 4096 bytes with unquoted cookie values.
Attribute values and response paths are limited to 1024 bytes. More than
64 Set-Cookie fields fail before processing. Output over 8192 bytes fails
without truncation. `with_cookies` rejects an existing Cookie header and
disables automatic redirects, even when no cookies match. Prepare each
subsequent URL separately to check its scope and path again.

## Decide whether to follow a redirect

`send_redirects` buffers the selected response. Its callback receives the
status, borrowed URL history through the current request and the resolved
target. Returning `.Stop` preserves the current method, Location and body.

```blood
namespace example

pub fn one_hop(move request: efferent.Request) -> efferent.Response
    needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    request.send_redirects { _status, history, _target =>
        if history.len() == 1 { .Follow } else { .Stop }
    }?
}
```

Only eligible redirects reach the callback. Zero allowed hops disables it.
An exhausted hop budget or a forbidden destination still fails. Callback
time counts against the total timeout. Following applies the same method,
body and credential rules as `send`. One-shot streaming exchanges return
redirects directly by default.

**Read a local receipt after a streamed POST**

Use `local.send_h1_follow_303(move upload, next, io, respond)` to opt in.
`next` and `io` work as in `exchange_h1`. The method buffers the reply
under the response limit and returns a `Response` without trailers. After
a complete POST reply with status 303 and one valid Location, `respond`
receives a fresh `http.ClientRequest` as in `Loopback.send`. This GET has
no body or upload headers. Each response has its own byte limit.

Zero allowed hops, absent Location, other methods and other statuses
(including 307) return the first response. A different origin also returns
the first response, even with `cross_origin`. Invalid or duplicate locations
and embedded credentials fail with `Error.Redirect`.
The GET response is final. The method never restarts the producer.
This option is in-process only.

For a byte exchange on both legs, call
`local.send_h1_follow_303_bytes(move upload, next, io, receipt_io)`.
Use a separate local script for `receipt_io`. It receives one `Write`
with the complete HTTP/1.1 GET and Host field, then `Headers` or `Body`
reads as needed. The target includes the query and omits the fragment.
Use percent escapes for spaces and non-ASCII bytes in the request target.
The same redirect rules and per-response limits apply. A failed receipt
ends the call without retrying either request. No socket is opened.

Use `stream_redirects_until` to consume the selected response incrementally.
The decision callback sees the same history as `send_redirects`. For example,
follow the first eligible hop and inspect the next response in place:

```blood
namespace example

pub fn inspect(move request: efferent.Request, stop: std.tasks.CancelSource,
    consume: (efferent.Head, [u8]) -> bool) -> efferent.Head
    needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    request.stream_redirects_until(stop, { _status, history, _target =>
        if history.len() == 1 { .Follow } else { .Stop }
    }, consume)?
}
```

`.Stop` selects the current response, including its original status and
Location. Followed bodies are closed without delivery. Each nonempty chunk
is borrowed for one callback. Return `true` to accept another read or
`false` to cancel. Signalling `stop` cancels the request even if the
consumer returns `true`. A pending provider call must return first.
The total timeout spans decisions, hops and consumption. A size limit or
read failure can follow partial delivery; already delivered bytes are never
replayed. Call `head.error_for_status()` to turn an error status into a failure.

### Inspect a response before reading

`stream_if_until` follows eligible redirects and calls `inspect` once for
the selected head, including an empty response. Return `.Skip` to close
the body unread and return that head, or `.Read` to receive its chunks.

```blood
namespace example

pub fn binary(move request: efferent.Request, stop: std.tasks.CancelSource,
    consume: (efferent.Head, [u8]) -> bool) -> efferent.Head
    needs { http.Client, std.sys.Clock } fails { efferent.Error } {
    request.stream_if_until(stop, { head =>
        if head.headers.get("Content-Type") == .Some("application/octet-stream") {
            .Read
        } else { .Skip }
    }, consume)?
}
```

Cancellation and the total deadline are checked again when inspection
returns, before skipping or reading. The consumer runs only for nonempty
chunks. Inspection does not automatically convert error statuses.

### Refuse a redirect

`try_stream_redirects_until` lets the policy fail with `RedirectRefused`.
Return `.Ok(.Stop)` to keep the redirect response, `.Ok(.Follow)` to
continue, or `.Err(efferent.RedirectRefused {})` to close the current
body unread and end the request with that separate failure.

```blood
namespace example

pub fn avoid_cycle(move request: efferent.Request, stop: std.tasks.CancelSource,
    consume: (efferent.Head, [u8]) -> bool) -> efferent.Head
    needs { http.Client, std.sys.Clock } fails { efferent.Error, efferent.RedirectRefused } {
    request.try_stream_redirects_until(stop, { _status, history, target =>
        let seen = false
        for url in history {
            if url == target { seen = true }
        }
        if seen { .Err(efferent.RedirectRefused {}) } else { .Ok(.Follow) }
    }, consume)?
}
```

The borrowed history includes the current URL. Redirect validation runs
first; duplicate or non-UTF-8 Location fields and unsafe targets fail
with `Error.Redirect` without invoking the policy. Neither inspection nor
refusal starts a fresh timeout. Cancellation remains cooperative.

## Policy

- Live requests require HTTPS. The live provider blocks private addresses by default. Supply a
  single-hop `http.Client`; Efferent handles redirects and retries itself.
- Follow up to ten same-origin redirects by default. Set `redirects: 0` to
  inspect the original status, Location and body. A 303 drops the body and
  selects GET except for HEAD. A 301 or 302 converts POST to GET. A 307 or
  308 preserves the request. `cross_origin: true` permits bodyless GET and
  HEAD across origins after clearing all headers. Downgrades are refused.
- `Policy.timeout` accepts `http.ClientTimeout`. `with_timeout` overrides it
  per request. `total_ms` spans hops, retries and body consumption; zero
  disables the total limit. The provider enforces connect, header and idle
  limits. A synchronous callback must return before cancellation or expiry
  can be observed.
- One attempt per hop by default. Set `retry: http.BackoffOptions { attempts: 3 }`
  for exponential backoff on eligible transport failures and HTTP 408, 425,
  429, 500, 502, 503 and 504. The policy honors Retry-After by default.
  Non-idempotent methods always get one attempt. Body reads never trigger replay.

The built-in dialers use system roots. Proxy configuration, custom trust
stores and shared HTTP/2 connections are outside this API.

## Development

Use Blood 0.0.27 with the locked official `http` and `tls` dependencies.
Run both selections from `libraries/efferent/`:

```sh
blood test src/h1_tests.blood src/h2_tests.blood src/request_tests.blood src/response_tests.blood src/exchange_tests.blood src/cookies_tests.blood src/upload_tests.blood --engine native
blood test src/fibers_tests.blood --engine vm
```

The concurrent request fixtures use `std.tasks.Tasks.Deterministic`. The VM
interleaves their fibers to check result order, cancellation and failure
isolation. Both selections use synthetic services and need no external hosts
or credentials.

MIT licensed. See [LICENSE](LICENSE).
