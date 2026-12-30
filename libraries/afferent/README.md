# Afferent

Afferent routes HTTP requests in Blood 0.0.27. One table drives in-memory
requests and an HTTP/1.1 server. An application supplies a `Handlers` layer,
so its state, network access and other effects stay explicit.

Use `afferent` and the official `http` package in the calling package.
This checkout pins its dependencies in `package.lock`.

## Install in a new standalone application

In your application’s `package.blood`, pin `toolchain` to `0.0.27` and
add just two direct dependencies:

- `afferent` from `https://github.com/DeandreT/bloodbank.git` using `.Git`,
  with `path` set to `libraries/afferent` and `rev` set to
  `1bd30c63b625de27fc3a691443e48efbd4ddf15f`.
- `http` from `.Blood`, which selects the official `v0.0.27` release.

Set `caps` separately on the application, the `afferent` dependency and
the `http` dependency. Give each the same six permissions: `.Clock`,
`.Fs`, `.Net`, `.Process`, `.Random` and `.Scheduler`.

Blood ignores grants in downloaded packages. Add these three grants to
your application’s `grants`, each with `source: .Blood` and a `via` path starting at `http`:

- `http` → `schedule`: `.Clock`
- `http` → `tls`: `.Fs`
- `http` → `tls.io`: `.Fs` and `.Net`

Your application supplies the `Handlers` layer for routing and the HTTP
services needed to serve requests.

Run `blood pkg lock` in the application directory. Review and commit
the application’s `package.lock`. Run `blood pkg fetch` to cache the
dependencies, then `blood check` to initialize the compiler store.
Use `blood check --frozen --read-only-store` to verify the same revision
without downloading packages or changing the store.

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
`tick_ms` and `drain_ms` control the intervals. The server then accepts no
new connections. An idle peer already accepted can still start its first request
during the drain and receive a response with `Connection: close`.

To stop admitting new work, set a shared application flag before returning
`.Stop`. Install `app.wrap("admission")` last so its `enter` runs first.
When the flag is set, use `fail afferent.reject(503)` in that hook to
decline the request before the handler runs. The stream `Drain` below
controls a separate group of connections.

The transport applies its own framing and buffer limits before dispatch.
`Router.limit` caps the decoded body in bytes (default 2 MiB).
Set the transport ceiling too when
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

For a buffered endpoint that accepts an omitted Content-Type, use
`optional_json`. Only an absent header produces `None`, even if bytes
were sent. A present header follows the same checks as `json`, including
400 for an empty JSON body. The router still applies its body limit.

```blood
let .Some(reading) = afferent.optional_json<Reading>(req)? else {
    return .Reply(http.Response.empty(204))
}
return .Reply(http.Response.json(200, reading))
```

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

Use one accepted socket per call. The caller sets timeouts and closes the
socket on every exit. The stream path rejects HEAD, CONNECT and upgrades.
It reads the raw request directly, so the buffered host's 16-slot limit
doesn't apply. Wildcard components containing encoded slashes must have
nonempty decoded parts without controls, backslashes or trailing dots or
spaces. The HTTP head size still bounds the target.

### Streaming middleware

Implement `StreamHandler.enter` for the names installed with `wrap` and
`wrap_routes`. Unknown hooks should fail closed (the default rejects with
500). The last installed outer hook enters first. After successful entries,
`authorize` receives the selected handler name, request head and mutable
context. Reject with `fail .Refused(403)` before `100 Continue`, body
decoding or another read. The initial head read may already contain payload
bytes. On return, `leave` observes each successful entry in reverse order,
including on failure. The completion flag is true when the handler succeeds
and the response finishes, including a header-only 204.
Buffered `Handlers` and streaming `StreamHandler` have separate providers.

Use `from_head<T>` with `FromHead` to extract an owned value in `authorize`.
`ctx.put(value)` and `Context.find<T>(ctx)?` store and read request-local JSON
snapshots. Implement `Extension.slot()` with a distinct, stable key per
type; reused keys replace the previous snapshot. Missing values return
`.None`; incompatible stored data fails with `.InvalidState`. Application
state can stay on the handler layer.

`flow.start_head(afferent.into_head(value))?` converts an `IntoHead` value
to status, media type and ordered header pairs. Override `rejection` to
convert a refusal before headers start. Rejections are empty 4xx/5xx
responses; the caller receives the original refusal. Repeated fields stay
in order. Supply at most 64 extra fields totaling 8192 bytes. The writer
owns framing, connection, upgrade, trailer, content type and Allow fields.
See [the checked handler](transfer_tests.blood) for both conversions.

### Finish an upload with 204 No Content

After consuming the request and saving the upload, call
`flow.finish_no_content([("ETag", "\"v2\"")])?` or
`flow.finish_no_content()?` and return. The same header checks apply.
The response ends at the blank line after the headers. It has no
`Content-Length`, `Transfer-Encoding`, payload or final chunk, so a zero
output byte budget is enough.

Read until `flow.read` returns false. For multipart input, finish every
field and consume the closing boundary. Calling `finish_no_content` early
fails with `Incomplete`. Use it instead of `start` or `start_head`, which
still reject 204. Starting a second response, finishing twice or writing
even an empty slice fails with `InvalidState`. A later failure cannot
retract bytes already sent or send a second response.

### Draining connections

Create `let group = afferent.Drain.open()` once. Give each worker a
`group.share()` handle and release every handle with
`std.sync.Shared.release_mutex(move group)` when finished. Wrap a
nonblocking wire in `afferent.Supervised(group, idle_ns)` alongside a
monotonic `std.sys.Clock`. Wire the base and wrapper together at `main`
or `test`. To install the wrapper in a helper, declare
`needs { afferent.StreamWire, std.sys.Clock }` and supply the base wire
and clock in the caller. Install the handler inside the supervised scope
so its I/O uses the wrapper. Calls returning `WouldBlock` must transfer
zero bytes. The wrapper retries them at 1 ms intervals up to the per-I/O
idle timeout, preserving partial write offsets.

`afferent.shutdown(group, grace_ns)` closes admission and sets a deadline
for accepted work. A zero grace period requests immediate cancellation.
Check `afferent.active_streams(group)` for outstanding exchanges. The caller
owns the listener and worker lifecycle. Cancellation is cooperative at I/O
boundaries: a blocking socket needs its own timeout, and a handler that
never returns or calls the wire cannot be interrupted here. Bytes already
accepted by the transport cannot be withdrawn.

#### Close idle sockets during shutdown

For one HTTP/1.1 exchange per accepted socket, install `CloseIdle` between
the nonblocking wire and `Supervised`. Give both layers the same `Drain`
group. Create a fresh stack for each peer and install the handler inside
it. This worker uses the `Relay` handler above and takes ownership of `fd`:

```blood
priv fn relay_on_wire(app: afferent.Router, group: std.sync.Shared<std.sync.Mutex<afferent.Drain>>)
    needs { afferent.StreamWire, std.sys.Clock } fails { afferent.StreamError } {
    provide { afferent.CloseIdle(group), afferent.Supervised(group, 10_000_000_000), Relay } {
        app.stream_one(65536)?
    }
}

pub fn relay_peer(app: afferent.Router, move fd: std.os.Fd,
    group: std.sync.Shared<std.sync.Mutex<afferent.Drain>>)
    needs { std.sys.Net, std.sys.Clock } fails { std.sys.IoError, afferent.StreamError } {
    defer std.sys.Net.close_quiet(move fd)
    std.sys.Net.set_nonblocking(fd, true)?
    provide { afferent.SocketWire(fd) } {
        relay_on_wire(app, group)?
    }
}
```

Stop accepting connections and call `afferent.shutdown(group, grace_ns)`.
If shutdown wins the group lock before the wire registers its first
positive read, `stream_one` returns `Cancelled` at a cancellation check.
The peer gets no HTTP response and reaches no middleware or handler. A read that
returns bytes after shutdown loses this race, even if the peer sent them
earlier. A registered byte, including a partial header, lets the exchange
continue within grace. Use an authorization hook for a stricter cutoff.

The worker closes its socket on return, including errors. Join workers
before releasing their resources: `active_streams` counts exchanges and
can reach zero before socket close. Cancellation is cooperative; the peer
may observe EOF or a reset. `Supervised` alone retains its existing grace
period for waiting peers. Buffered `Router.serve` is unchanged.

#### Streaming reads and writes

`read` clears its destination, decodes fixed-length or chunked input and
returns false at completion. Reads and response frames are capped at 8 KiB.
`app.limit` bounds total decoded input; `stream_one` takes the output byte
budget. Call `flow.start(status, media_type)?` before writing to override
the binary 200 default. Each `write` finishes its short writes before
returning. For chunked responses, only a successful handler that
consumed the entire request gets a final chunk. A failure after headers
leaves the response truncated. See [transfer_tests.blood](transfer_tests.blood)
for a transport that withholds the second packet until the first reply arrives.

`afferent.replay` encodes a finite slice of `http.SseEvent`. For a live
topic, declare `needs { http.SseHub }` on the handler layer, provide an
active hub and return `afferent.events(ctx, "readings")?`. An inactive or
full hub returns 503. Pass `http.SseConfig` to set heartbeat and queue limits.

For a finite snapshot in delivery order, give each event a unique,
nonempty ID. A handler can resume after the client's last accepted ID:

```blood
let rows: Vec<http.SseEvent> = [
    http.SseEvent { id: "9", data: "first" },
    http.SseEvent { id: "10", data: "second" },
]
let cursor = req.header("Last-Event-ID")
return .Reply(afferent.replay_after(rows, cursor, 65536)?)
```

IDs match exactly. An absent cursor selects all events; the newest ID
selects an empty body. An unknown ID returns 409 so the client can request
a fresh snapshot. Invalid snapshots return 500. The byte cap includes all
encoded fields and line breaks in the selected body. Overflow returns 413
without a partial body. Joining a live subscription is a separate step.

For an HTTP/1.1 upgrade return
`afferent.websocket(req, http.FlightId.new(7), ["samples"])?` from a GET
handler. Protocol selection follows the server's preference order. Implement
`Handlers.upgraded` to take the detached connection after the 101 flush.
`conn.into_fd()` yields the socket and any bytes received with the handshake;
process those bytes first. Use `http.ws_decode_frame` and `http.ws_encode_frame`
with application-defined limits and message handling. The default hook
returns the connection to the host for closure. The official handshake
cryptography is experimental and unaudited.

### Scoped WebSocket sessions

To handle a detached socket in the current task, install an `UpgradeHandler`
and pass the connection to `with_upgraded` from `Handlers.upgraded`. For
example, this handler echoes complete text and binary messages:

```blood
priv layer Echo: afferent.UpgradeHandler {
    fn message(kind: afferent.MessageKind, data: [u8], mut reply: afferent.UpgradeReply)
        fails { afferent.UpgradeError } {
        reply.send(kind, data)?
    }
}
```

Inside a handler layer with a shared `group` from `afferent.Drain.open()`
and `needs { std.sys.Net, std.sys.Clock }`, implement the hook as follows:

```blood
fn upgraded(_meta: http.RequestMeta, _flight: http.FlightId, move conn: http.DetachedConn)
    -> Option<http.DetachedConn> {
    provide { Echo } {
        let _ = try afferent.with_upgraded(group, move conn,
            afferent.UpgradeLimits { message_bytes: 4096, reply_bytes: 4096 })
    }
    .None
}
```

The hook runs after the 101 flush. It consumes and closes the socket even
on refusal or error. It occupies the calling task until return. A shared
reactor should transfer the detached connection to a dedicated, joined
worker before calling this function. The adapter starts no tasks. Keep
the group alive through all workers and release each shared handle once.

The decoder reads the detached prefix first (default cap 64 KiB). It checks
client masking, fragment order and complete text encoding. Each message
and its single optional reply default to 1 MiB each. The payload slice
lasts for one callback. Replies flush before the next message. Ping and
close responses use a separate control budget of 125 bytes. A partial
frame or unfinished fragmented message at EOF yields `Truncated`.

`shutdown` refuses new sessions. An admitted session can finish a message
and its reply within grace, then returns `Drained` and discards unread input.
Expiry and cooperative cancellation interrupt retries. Keep callbacks short:
cancellation cannot preempt handler code. The idle timeout defaults to 30
seconds per stalled read or write. Only a peer close gets a close echo.

For a custom transport, call `with_upgraded_wire(group, move prefix, limits)`
after the handshake flush with a nonblocking `StreamWire`, clock and handler.
Provide the base wire directly. Its `begin` must refuse an unfinished handoff;
each successful begin gets one `end` before registration release. The caller
owns the transport and must clean up a refused handoff.

### HTTP/2

`app.respond_h2(message)` handles complete buffered `http.H2Message` requests
from a caller-managed HTTP/2 connection. Send its result with
`socket.respond(stream_id, move response)?`. This adapter uses the in-memory
HTTP exchange and its header limits. It requires UTF-8 field values and
rejects trailers and CONNECT with 501. The caller manages TLS, protocol
negotiation, stream assembly and flow control. The socket host for `stream_one`
and upgrades uses HTTP/1.1.

To opt into request trailers on complete buffered `http.H2Message` requests,
call `app.respond_h2_with_trailers(message)` (or pass an explicit `http.Config`).
It uses the same routing, middleware, JSON extraction, body limits, HEAD
handling and response shaping as `respond_h2`, while keeping `respond_h2`
strictly 501 on trailers. Validated request trailers arrive in wire order with
duplicates intact on `ctx.trailers` (`Vec<(str, str)>`). Trailers never enter
`req.header(...)`, routing metadata or credentials, and never carry over
between requests.

```blood
fn handle(name: str, req: http.Request, ctx: afferent.Context)
    -> http.Outcome fails { http.Answered } {
    if name == "submit" {
        let reading = afferent.json<Reading>(req)?
        let digest = ""
        for field in ctx.trailers {
            if field.0 == "content-digest" {
                digest.clear()
                digest.push(field.1)
            }
        }
        let reply = http.Response.json(201, reading)
        if !digest.is_empty() { return .Reply(reply.with_header("X-Digest", digest)) }
        return .Reply(move reply)
    }
    fail afferent.reject(404)
}
```

Before dispatch, `respond_h2_with_trailers` rejects malformed trailers (non-UTF-8
bytes, empty or uppercase names, pseudo-headers, invalid tokens, control bytes
or leading/trailing spaces or tabs) and forbidden framing, routing,
authentication, modifier or payload-control trailer fields with 400. Trailer
count and total field-list bytes (32 plus name and value length per field) are
bounded by the smaller of `config.max_headers` / `config.max_head` and
`http.H2_MAX_FIELDS` / `http.H2_MAX_LIST`; exceeding either returns 431 before
dispatch. The request head and trailers use separate field counts and byte budgets.
CONNECT stays 501, and length, Host/`:authority` and 413 checks
remain unchanged. See [h2_tests.blood](h2_tests.blood) for buffered HTTP/2
examples.

For incremental uploads, open `http.H2Conn` in streaming mode. Pass the
first validated request HEADERS to `router.start_h2(head, move handler)?`
once. Keep the resulting `H2Request` under its stream ID. Each request
owns an `H2Handler` implementation. In `authorize`, use the stream ID,
selected route name, request head and context to choose the destination
and save request-local state. The head retains the query; routing matches
the path alone. Wrapped routes require `enter` to admit each hook; the
default denies access. `leave` runs in reverse order.

```blood
let count = request.receive(move event)?
if count > 0 {
    server.release_stream_capacity(request.stream(), count, mut replies)?
}
```

Dispatch only matching DATA, trailers and resets to `receive`. The smaller
of the router and selected route limits applies before each delivery.
`data` accepts the whole borrowed chunk or fails. Return credit only once:
if your consumer tracks accepted bytes, use its drained count instead of
adding it to the count from `receive`.

Terminal headers can finish during `start_h2`. Terminal DATA and trailers
also call `finish` exactly once. Reset, refusal during delivery and limit
overflow call `cancel`. Check `closed()` before keeping a request for more
events. The caller handles stream lookup, connection errors, GOAWAY, socket
I/O, flow control, responses and shutdown. See the
[paired upload example](../../examples/upload/README.md).

See [router_tests.blood](router_tests.blood) for complete in-memory examples.

## Combining routes

```blood
let app = afferent.Router.new()
app.route(.Get, "/items", "list")?
let writes = afferent.Router.new()
writes.route(.Post, "/items", "create")?
writes.wrap("authorize")
app.merge(move writes)?
app.wrap("audit")
```

`merge` consumes its argument even on failure. Duplicate methods, ambiguous
capture names and competing explicit 404 or 405 handlers raise `RouteError`
before changing the destination. Existing wrappers stay with their endpoints.
A path miss uses the explicit fallback's wrappers, or the receiver's if neither
sets one. A method miss uses the first matching route's table wrappers. The
receiver's body cap remains an upper bound. Install common wrappers after
merging to cover future registrations and both tables.
On a method hit the selected endpoint determines the stripped path, including
explicit HEAD and implicit GET handling. Nested method misses retain table
and union wrappers, excluding endpoint-only wrappers.

## Reading multipart uploads

Inside `StreamHandler.run`, select multipart before any raw body read:

```blood
flow.multipart(req, afferent.FormLimits { fields: 8, field_bytes: 65536 })?
let data = std.bytes.Bytes.new()
loop {
    let .Some(field) = flow.next_field()? else { break }
    while flow.field_chunk(mut data)? {
        if field.name == "sample" { flow.write(data.view_of())? }
    }
}
```

Drain every field, including ignored ones. Metadata is owned. Each successful
chunk replaces `data` with up to 8192 bytes. A final payload can arrive before
the closing line is validated. Continue until `field_chunk` returns false.
Invalid transitions such as reopening the form or mixing raw reads with
field reads invalidate the transfer even if the handler catches the error.
Repeated names keep wire order. Treat filenames
as untrusted labels. Propagate errors; output already sent cannot be recalled.
The router counts all decoded body bytes, including delimiters and headers.
Default per-form limits are 128 fields, 8192 header bytes per field including
the blank line, and no additional field payload cap. Exceeding a cap gives
413. An unsupported media type gives 415; malformed or truncated forms give 400.

This reader accepts `multipart/form-data` with one boundary parameter (1–70
ASCII letters, digits, dots, underscores or hyphens; quotes optional). Use
CRLF lines, one `Content-Disposition: form-data` with `name` and optional
`filename`, and optionally one `Content-Type`. A name or filename can be a
token or a quoted UTF-8 string without escapes. Semicolons inside quotes
are literal, so `filename="a;b.csv"` yields `a;b.csv`. Other part headers, nested
decoding, preambles and epilogues are unsupported. The closing delimiter may
end at EOF or have a single CRLF. See [multipart_tests.blood](multipart_tests.blood).
