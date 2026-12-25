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
- `with_stream` pulls owned chunks until `None`. Uploads are buffered before
  transmission. The default upload and response limits are each 16 MiB.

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

## Policy

- HTTPS only. The live provider blocks private addresses by default. Supply a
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

The live path uses system roots. HTTP/2 negotiation, proxy configuration,
custom trust stores and incremental socket uploads are outside this API.

## Development

Use Blood 0.0.23 and its official `http` package. Resolve dependencies with
`blood pkg lock`, then run `blood test`. The tests inject deterministic
services; they need no external hosts or credentials.

MIT licensed. See [LICENSE](LICENSE).
