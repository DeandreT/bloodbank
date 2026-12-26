# Afferent

Afferent routes HTTP requests in Blood 0.0.23. One table drives in-memory
requests and an HTTP/1.1 server. An application supplies a `Handlers` layer,
so its state, network access and other effects stay explicit.

Use `afferent` and the official `http` package in the calling package.
This checkout pins its dependencies in `package.lock`.

## A small application

```blood
namespace sensors

@derive(Copy, std.Json)
pub struct Reading { pub value: u64 }

pub layer Stations(zone: str): afferent.Handlers {
    fn handle(name: str, req: http.Request, ctx: afferent.Context)
        -> http.Outcome fails { http.Answered } {
        if name == "read" {
            let id = ctx.number("id")?
            return .Reply(http.Response.ok("$zone/$id"))
        }
        if name == "submit" {
            let reading = afferent.json<Reading>(req)?
            return .Reply(http.Response.json(201, reading))
        }
        fail afferent.reject(404)
    }
}

pub fn routes() -> afferent.Router fails { afferent.RouteError } {
    let app = afferent.Router.new()
    app.route(.Get, "/stations/{id}", "read")?
    app.route(.Post, "/readings", "submit")?
    app
}

test "a station belongs to its configured region" {
    let app = routes()?
    provide { Stations("south") } {
        let answer = app.call(http.TestReq.get("/stations/3"))
        assert answer.body_text()? == "south/3"
    }
}

pub fn main() fails { afferent.RouteError, std.sys.IoError, http.RouteConflict } {
    let app = routes()?
    provide { std.sys.Host, Stations("south"), http.Ticker.None,
              http.SseHub.None, http.WorkerLane.None, http.PipeLane.None } {
        app.serve(8080)?
    }
}
```

`Router.serve` accepts an optional `http.ServeOptions`. Supply a custom
`http.Ticker` whose `on_tick` returns `.Stop` to begin graceful drain;
`tick_ms` and `drain_ms` control the intervals. The transport applies its
own framing and buffer limits before dispatch. `Router.limit` caps the
decoded body in bytes (default 2 MiB). Set the transport ceiling too when
bounding memory. For an incremental source, use `Collector.new(limit)`,
`append(chunk)?` and `finish()`. An oversized chunk fails with 413 and
leaves the accepted prefix intact.

## Matching and middleware

- Register a method, pattern and handler name with `route`. Literal segments
  take priority over `{key}`, then `{*tail}`. A tail includes slashes and
  must be nonempty. A trailing slash is significant. Use `shorthand` for
  `:key` and `*tail`. Ambiguous names and duplicate registrations fail
  during setup.
- `app.nest("/region/{region}", child)?` mounts a snapshot. The child root
  matches the prefix itself. `ctx.path` excludes the prefix; `req.path()`
  retains the original bytes. `ctx.pattern` includes the mount. Captures
  decode once after matching; `+` remains literal. A malformed capture
  produces 400. Treat captures as untrusted input, especially in file paths.
- The buffered HTTP host accepts `%2F` and `%2f` inside named captures
  and wildcard components. Only literal `/` separates route segments.
  For paths containing encoded slashes, the host allows up to 16 capture
  slots, counting each wildcard component separately. It rejects empty
  or dot/space-terminated encoded subsegments, controls and backslashes.
- Missing paths return 404. Unsupported methods on a matched path return
  405 with `Allow`. HEAD uses GET unless explicitly registered. Assign
  `app.missing` or `app.disallowed` a `.Some("handler")` to customize these
  responses. A custom method fallback can read `ctx.allow`.
- `wrap("audit")` covers all requests, including misses. `wrap_routes("auth")`
  covers only endpoints already registered. The last global wrapper enters
  first, followed by route wrappers in reverse installation order. Successful
  `enter` calls unwind through `leave`, including on handler rejection.
  `ctx.extensions` holds per-request strings. Put typed application state in
  layer parameters. For example, add this operation to `Stations`:

```blood
fn enter(name: str, req: http.Request, mut ctx: afferent.Context) fails { http.Answered } {
    if name == "auth" && req.bearer().is_none() { fail afferent.reject(401) }
    ctx.extensions.insert("region", zone.clone())
}
```

Use `ctx.param`, `ctx.number`, `ctx.extension`, `afferent.header` and
`afferent.text` with `?`. For `@derive(http.Query)` records,
`afferent.query<T>` decodes the query string and `afferent.form<T>` reads
it for GET/HEAD or a URL-encoded body for writes. JSON accepts
`application/json` and `application/*+json`: missing or unsupported type
returns 415, invalid syntax 400, and incompatible values 422. Build replies
with `http.Response`, `afferent.redirect`, or `fail afferent.reject(status)`.

## Streams and protocol boundaries

For incremental HTTP/1.1 input and output, give `Router.stream_one` a
`StreamWire` and a `StreamHandler`. The handler gets the matched route,
request head and captures before the host waits for the body. Read payload
bytes from `Transfer`; `req.body_bytes()` is empty in this interface.

```blood
pub layer Relay: afferent.StreamHandler needs { afferent.StreamWire } {
    fn run(name: str, _req: http.Request, _ctx: afferent.Context, mut flow: afferent.Transfer)
        fails { afferent.StreamError } {
        if name != "relay" { fail .Refused(404) }
        let part = std.bytes.Bytes.new()
        while flow.read(mut part)? {
            flow.write(part.view_of())?
        }
    }
}

pub fn exchange(fd: std.os.Fd) needs { std.sys.Net }
    fails { afferent.RouteError, afferent.StreamError } {
    let app = afferent.Router.new()
    app.limit = 65536
    app.route(.Post, "/relay", "relay")?
    provide { afferent.SocketWire(fd), Relay } {
        app.stream_one(65536)?
    }
}
```

Use one accepted blocking socket per call. The caller sets timeouts and
closes the socket on success or failure. Cancellation is checked between
I/O operations. The stream path rejects HEAD, CONNECT, upgrades and routes
with buffered middleware; put authorization in the stream handler.

`read` clears its destination, decodes fixed-length or chunked input and
returns false at completion. Reads and response frames are capped at 8 KiB.
`app.limit` bounds total decoded input; `stream_one` takes the output byte
budget. Call `flow.start(status, media_type)?` before writing to override
the binary 200 default. Each `write` finishes its short writes before
returning. Propagate failures with `?`: only a successful handler that
consumed the entire request gets a final chunk. A failure after headers
leaves the response truncated. See [transfer_tests.blood](transfer_tests.blood)
for a transport that withholds the second packet until the first reply arrives.

`afferent.replay` encodes a finite slice of `http.SseEvent`. For a live
topic, declare `needs { http.SseHub }` on the handler layer, provide an
active hub and return `afferent.events(ctx, "readings")?`. An inactive or
full hub returns 503. Pass `http.SseConfig` to set heartbeat and queue limits.

For an HTTP/1.1 upgrade return
`afferent.websocket(req, http.FlightId.new(7), ["samples"])?` from a GET
handler. Protocol selection follows the server's preference order. Implement
`Handlers.upgraded` to take the detached connection after the 101 flush.
`conn.into_fd()` yields the socket and any bytes received with the handshake;
process those bytes first. Use `http.ws_decode_frame` and `http.ws_encode_frame`
with application-defined limits and message handling. The default hook
returns the connection to the host for closure. The official handshake
cryptography is experimental and unaudited.

`app.respond_h2(message)` handles complete buffered `http.H2Message` requests
from a caller-managed HTTP/2 connection. Send its result with
`socket.respond(stream_id, move response)?`. This adapter uses the in-memory
HTTP exchange and its header limits. It requires UTF-8 field values and
rejects trailers and CONNECT. The caller manages TLS, protocol negotiation,
stream assembly and flow control. Live streams and upgrades use the
HTTP/1.1 host.

See [router_tests.blood](router_tests.blood) for complete in-memory examples.
