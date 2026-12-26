# Efferent

Efferent is a Blood 0.0.23 HTTPS client. Build a request, choose a response
consumer and provide `http.Client` and `std.sys.Clock` at the call site.
The same code runs against a live connection pool or an isolated responder.

**Experimental:** Blood's TLS implementation is unaudited. Use synthetic data
and keep this client out of production.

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

At the program root, call `submit` inside `provide { http.Client.Host } { ... }`.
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
    needs { std.sys.Net, std.sys.Poll, std.sys.Clock, std.sys.Random, std.sys.TlsRoots, http.HostLookup }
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

The root can supply these services with `provide { http.Client.Host }`.
Each call dials one HTTPS origin with system roots, refuses private addresses
and requires ALPN `h2`. Negotiation failure ends the call. This path makes
one attempt on one connection and exposes redirects directly, regardless
of the buffered client's retry and redirect settings. This prevents replay
of producer data. Do not combine `upload_h2` with a preexisting body.

The producer receives a positive byte allowance capped at 16 KiB and at the
current connection and stream credit. Return `Chunk { data, done: true }`
on the last call, including an empty final chunk for an empty source.
Return `.Err(efferent.Error.Cancelled)` to abort. A nonfinal empty chunk is
an error. Efferent flushes each piece before pulling another and returns
response credit after the consumer accepts the bytes. Fixed parts and
framing count toward both the form limit and the request upload limit.
An error during streaming can leave the peer with a partial upload.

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

Use Blood 0.0.23 with the locked official `http` and `tls` dependencies.
Run both selections from `libraries/efferent/`:

```sh
blood test src/h1_tests.blood src/h2_tests.blood src/request_tests.blood src/response_tests.blood src/exchange_tests.blood --engine native
blood test src/fibers_tests.blood --engine vm
```

The concurrent request fixtures use `std.tasks.Tasks.Deterministic`. The VM
interleaves their fibers to check result order, cancellation and failure
isolation. Both selections use synthetic services and need no external hosts
or credentials.

MIT licensed. See [LICENSE](LICENSE).
