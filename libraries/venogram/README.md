# Venogram

Venogram records structured events and the lifetimes of related operations.
It uses Blood 0.0.27 and the standard library. Application code chooses a
`Subscriber` and gives each execution context its own `Context.Local`.

## Record a batch

```blood
pub fn batch() -> Vec<venogram.Record> fails { venogram.Undeclared } {
    let recorder = venogram.Recorder.new()
    defer recorder.close()
    provide { venogram.Context.Local, venogram.Subscriber.Recording(recorder) } {
        let job = venogram.span(venogram.site(.Info, "oven", "batch"), [
            venogram.field("batch.id", .Unsigned(31)),
            venogram.field("passed", .Empty),
        ])
        defer job.close()
        job.in_scope() {
            venogram.event(venogram.site(.Debug, "oven", "reading"), [
                venogram.message("stable"),
                venogram.field("temperature", .Float(123.5)),
            ])
        }
        job.record("passed", .Bool(true))?
    }
    recorder.drain()
}
```

The records are `Open`, `Enter`, `Event`, `Exit`, `Update`, `Close`. The event's
`parent` equals the opening record's `id`. Open and close include complete
field snapshots; `record_all` checks every key before applying changes in order.
An undeclared key fails the whole update. Use unique keys at creation;
`Record.find` returns the first match. A missing key returns `.None`, while
a declared placeholder returns `.Some(.Empty)`.

`site` accepts a `std.log.Level`, target and name. Supply a `Metadata` literal
to include `module_path`, `file` and `line`. Values preserve signed and
unsigned integers, floats, booleans, text, byte arrays and error descriptions.
Keep sensitive data out of the fields. The recorder is unbounded: `snapshot`
copies its contents and `drain` transfers all accumulated records.

## Select sites

```blood
let filter = venogram.Filter {
    minimum: .Some(.Warn),
    rules: [
        venogram.Rule { target: "oven", minimum: .Some(.Info) },
        venogram.Rule { target: "oven", kind: .Some(.Event), minimum: .Some(.Debug) },
        venogram.Rule { target: "private", minimum: .None },
    ],
}
provide {
    venogram.Context.Local,
    venogram.Subscriber.Recording(recorder),
    venogram.Subscriber.Filtered(filter),
} {
    venogram.event_lazy(venogram.site(.Debug, "oven", "sample"), .Current) {
        [venogram.field("reading", .Signed(-12))]
    }
}
```

Severity runs from Trace through Debug, Info, Warn and Error. The last matching
exact target and optional kind sets the inclusive minimum. `event_lazy` builds
fields only after the subscriber accepts a site. Use `Subscriber.enabled` to
avoid expensive span arguments. An accepted span still completes after the
switch turns off. A disabled span runs its body in the existing context and
emits no records.

For live changes, pass a `Switch` handle to `Subscriber.Switch`. The layer
borrows it and reads its current setting for every new span or event. Call
`share()` for another independently owned handle to the same setting. Close
each owned handle once. The switch releases its mutex before calling the
subscriber.

```blood
pub fn sample(active: venogram.Switch) -> Vec<venogram.Record> {
    let recorder = venogram.Recorder.new()
    defer recorder.close()
    let writer = active.share()
    defer writer.close()
    provide {
        venogram.Context.Local,
        venogram.Subscriber.Recording(recorder),
        venogram.Subscriber.Switch(active),
    } {
        let meta = venogram.site(.Info, "oven", "sample")
        venogram.event(meta, [venogram.message("first")])
        writer.set(false)
        venogram.event(meta, [venogram.message("second")])
    }
    recorder.drain()
}

test "disable samples after the first reading" {
    let active = venogram.Switch.new(true)
    defer active.close()
    let rows = sample(active)
    assert rows.len() == 1
    assert !active.is_enabled()
}
```

## Context and polling

Each `in_scope` restores its caller on return or propagated failure. Reserve
`Context.replace` for context providers. To start an independent tree pass
`.Root` as the last argument to `span` or `event`. To continue work elsewhere,
capture `Context.current()` and pass `.Explicit(id)` in the receiving scope.
`span.follows(id)` adds a causal edge without changing the tree.

```blood
let work = venogram.span(venogram.site(.Info, "queue", "page"), [
    venogram.field("slot", .Unsigned(4)),
])
let task = venogram.instrument(move work, 0u64)
let ready: Option<u64> = task.poll { page =>
    page += 1
    venogram.event(venogram.site(.Info, "queue", "read"), [])
    if page == 2 { .Some(page) } else { .None }
}
if ready.is_none() {
    let update = try task.record("slot", .Unsigned(19))
    assert update.is_ok()
}
let pages_read = task.close()
```

One call to `poll` performs one step. After `.None`, schedule another step or
cancel by calling `close`. After `.Some`, close the task to retrieve its state.
The caller controls scheduling and must stop polling after completion. Every
step leaves its span before yielding. Keep a span under the same subscriber
from creation through close. Use a fresh local context in each concurrent task;
the subscriber can be shared. IDs are local to the runtime.

Between polls, `task.record(key, value)` and `task.record_all(fields)` update
the same span without entering it. Both need only `Subscriber`. An undeclared
key fails with `Undeclared` and leaves the whole batch unapplied. Successful
updates appear as `Update` records and in the final `Close` snapshot.

## Keep a task's lifecycle with its recorder

`Recorder.bind` creates a `Bound<S>` with its own handle to the recorder.
Use it when a different `Subscriber` may be installed before the next poll
or cancellation. The opening, synchronous and polled entries, exits, updates
and close go directly to the chosen recorder, including when the ambient
subscriber is silent. A poll uses the caller's local context and restores it
on return or failure.

```blood
let owner = venogram.Recorder.new()
defer owner.close()
provide { venogram.Context.Local, venogram.Subscriber.Recording(owner) } {
    let task = owner.bind(venogram.site(.Info, "press", "run"), [
        venogram.field("progress", .Empty),
    ], 0u64)
    provide { venogram.Subscriber.Silent } {
        let pending: Option<u64> = task.poll { count =>
            count += 1
            .None
        }
        assert pending.is_none()
        let changed = try task.record("progress", .Unsigned(1))
        assert changed.is_ok()
        let count = task.close()
        assert count == 1
    }
}
let lifecycle = owner.drain()
```

Binding selects a recorder explicitly. It does not capture arbitrary service
layers or their filters. Filter before binding when needed. Events issued
separately still use their own scoped `Subscriber`. Use `.Root` or an explicit
parent when the ambient span belongs to a different destination. Each call to
`Recorder.share()` creates another handle to the same buffer; close each
handle once. `Bound.close()` releases the task's handle and returns its state.
Serialize polls and cancellation through the task's single owner.

### Route nested work during a poll

Use `Bound.poll_with` when the step needs to send events or open children
on its task's recorder. The second argument is a borrowed `PollContext` for
this step. Its `event` and `child` methods default to the current local span
and also accept `.Root` or `.Explicit(id)`.

```blood
let owner = venogram.Recorder.new()
defer owner.close()
provide { venogram.Context.Local, venogram.Subscriber.Silent } {
    let task = owner.bind(venogram.site(.Info, "press", "run"), [], 0u64)
    let ready: Option<u64> = task.poll_with { count, ctx =>
        count += 1
        ctx.event(venogram.site(.Debug, "press", "start"), [])
        let child = ctx.child(venogram.site(.Info, "press", "check"), [])
        defer child.close()
        child.in_scope() {
            ctx.event(venogram.site(.Info, "press", "result"), [
                venogram.field("aligned", .Bool(true)),
            ])
        }
        .Some(count)
    }
    assert ready == .Some(1)
    let completed = task.close()
    assert completed == 1
}
```

Each poll enters the task once. Yielding, completing or propagating a failure
restores the caller's local parent. Calls through `ctx` explicitly select the
recorder. Ordinary events still use their own scoped subscriber. Apply any
desired filters before sending an explicit recording.

### Share one live span

`Recorder.shared_span` opens a `SharedSpan`. Each `share()` retains the same
ID, recorder and declared fields. Each handle must be closed once. The last
release writes a single `Close` with the final values.

```blood
let recorder = venogram.Recorder.new()
defer recorder.close()
provide { venogram.Context.Local } {
    let run = recorder.shared_span(venogram.site(.Info, "press", "run"), [
        venogram.field("sheets", .Empty),
    ])
    let writer = run.share()
    let worker = run.share()
    run.close()
    let change = try writer.record("sheets", .Unsigned(24))
    assert change.is_ok()
    writer.close()
    let active = worker.in_scope() { venogram.Context.current() }
    assert active == worker.id()
    worker.close()
}
```

`record_all` validates and applies a batch under the span's mutex. Scope
bodies run outside that lock. Entering another share while the same ID is
current uses the existing entry. Give each worker a fresh `Context.Local`
for independent entries. Shared handles are recorder-specific and remain
live until the final release. A closed ancestor retained by `LogAdapter`
only supplies metadata to existing descendants.

## Send structured events to `std.Log`

Install `Subscriber.Log` under your configured `std.Log` provider. Give each
worker a fresh `Context.Local` and share the subscriber across workers.
`LogAdapter.new(256)` accepts up to 256 live or retained spans. Close the
adapter after the workers and their spans finish.

```blood
pub fn print_batch() -> venogram.LogCounts needs { std.Log } {
    let adapter = venogram.LogAdapter.new(256)
    defer adapter.close()
    provide { venogram.Context.Local, venogram.Subscriber.Log(adapter) } {
        let batch = venogram.span(venogram.site(.Info, "press", "batch"), [
            venogram.field("run", .Unsigned(42)),
        ])
        defer batch.close()
        batch.in_scope() {
            venogram.event_lazy(venogram.site(.Debug, "press", "sheet"), .Current) {
                [venogram.field("aligned", .Bool(true)), venogram.message("checked")]
            }
        }
    }
    adapter.counts()
}
```

The adapter asks the destination about each event before evaluating lazy
fields. It retains span metadata and updates across filter changes. On an
event it copies the resolved parent chain under a mutex, releases the mutex,
opens temporary log scopes from root to leaf, emits once with an explicit
context, and ends the scopes in reverse order. Yielded tasks leave no log
scopes on the scheduler.

A child can outlive its parent. Close the parent after opening the children:
their events still include its original ID, metadata and final field values.
A closed ID cannot directly parent a new event or span. The adapter releases
the retained frame when its last child is reclaimed, walking back through
closed ancestors. `counts().live` counts open spans, and `counts().retained`
counts closed ancestors still occupying capacity. Both count toward the
32-frame limit along a single delivery path.

Use a dedicated destination without unrelated ambient spans. `std.Log` uses
an absent context for a root, and some providers attach their own ambient
context in that case. Disable destination lifecycle formatting when counting
operations: temporary scopes have per-delivery IDs and durations. Use
`adapter.counts()` for actual opens, enters, updates, exits, closes and live
spans. Do not route output back into the same subscriber.

The log message is the event name. Target, level and span names use the
corresponding log arguments. Text, signed and unsigned integers, floats and
booleans keep their types. A `message` field stays a field. Errors become
text, bytes become lowercase hex, and empty placeholders are omitted. Optional
source and identity fields use `venogram.module`, `venogram.file`,
`venogram.line`, `venogram.id` and `venogram.parent`. User keys beginning
with `venogram.` gain a `venogram.user.` prefix.

`LogCounts` reports span refusals for capacity or invalid parent IDs (`refused`),
events with unavailable ancestors (`missing`), paths over 32 spans
(`too_deep`) and events dropped
when an enabled destination refuses a scope (`rejected`). A filtered ancestor
is skipped and counted in `filtered_parents`; enabled descendants still
reach the nearest visible parent. Causal links have no log equivalent and
increment `links_omitted`. `emitted` counts calls to the destination, which
may independently discard output. Capacity limits the span count; callers
should bound individual field sizes.

## Bind a task to an explicit log destination

`LogAdapter.bind` retains the adapter and takes a concrete `LogTarget`.
Use owned configuration or shared handles for a task you poll repeatedly.
Stored views can keep a borrow live across polls or prevent closing the task.

`LogTarget.accepts` and `send` have no `needs` clause. Check interest using
state available to the target. If a self-contained `std.Log` layer can run
entirely from that state, `send` can provide it locally and call
`snapshot.emit()`. Binding does not grant access to the caller's services.

For a provider that needs application services, let `send` take ownership
of the snapshot. Have the application provide the intended `std.Log` layer
and pass the snapshot to a helper with `needs { std.Log }`. The snapshot
owns its path even after the task closes. A rejected site skips lazy field
construction. Once captured, the fields already exist; the provider can
still filter delivery. `counts().emitted` counts successful handoffs as
reported by the target, so count final writes at the provider.

The [parcel scanner example](../../examples/venogram/README.md) polls under
a different log provider, restores the caller's context and delivers through
the scanner's provider.

```blood
pub fn run_sheet<D: ?Discard + venogram.LogTarget>(adapter: venogram.LogAdapter,
    move target: D) -> (u64, D) needs { venogram.Context } {
    let task = adapter.bind(move target, venogram.site(.Info, "press", "sheet"),
        [venogram.field("step", .Unsigned(1))], 0u64, .Root)
    let ready: Option<u64> = task.poll_with { turn, ctx =>
        turn += 1
        ctx.child(venogram.site(.Info, "press", "fold"), []) {
            ctx.event_lazy(venogram.site(.Debug, "press", "done"), .Current) {
                [venogram.field("step", .Unsigned(turn))]
            }
        }
        .Some(turn)
    }
    assert ready == .Some(1)
    task.close_with_target()
}
```

`close_with_target` closes the span and returns the final state and the
original target. Release any shared handles in that target when finished.
Use `close` to return only the state when the target satisfies `Discard`.

Use `ctx.event_lazy` for task output. Ordinary `std.Log` calls still use
their caller's provider. The task captures no ambient service. Each poll
enters the task once; `ctx.child` opens, enters, exits and closes a child
within its callback. Both scopes restore the previous local parent on
failure. The step borrows the state and destination for one call. Return
an owned result in `.Some`, copying or cloning any data you need to keep.
Return `.None` to yield and close once on completion or cancellation.
Serialize access to the task.
Use a fresh `Context.Local` per worker. `ctx.event_lazy` checks target
interest before building fields. If you call `LogAdapter.dispatch` directly,
check interest yourself before building the record. Missing parents and
capacity refusals are reported through the same adapter counters as ordinary
delivery.

### Update related fields between polls

Use `task.record` for a single field or `task.record_all` to change several
declared fields together on a `LogBound`. For example, if the task opened
with `step` and `phase`, update both before the next poll:

```blood
task.record_all([
    venogram.field("step", .Unsigned(2)),
    venogram.field("phase", .Text("fold")),
])?
```

The first undeclared key fails with `Undeclared` and leaves every value
unchanged. You can correct the batch and try again on the same task.
Repeated keys apply in order, so the last value wins. For a span tracked
by the bound adapter, a valid nonempty batch counts as one update without
entering the span or sending an event. An empty batch does nothing.

### Report a failed poll

Use `task.poll_report` when the step returns `Result<Option<R>, X>`.
A pending or ready step returns its value without building an event. On
`.Err`, the bound destination checks interest while the task span is
current. If accepted, the mapper borrows the error and builds fields for
one event under that span. The caller gets the original result even when
delivery is filtered or refused. The mapper must be infallible.

Each poll takes ownership of its event metadata, even when the step
succeeds. Pass a fresh site directly, or pass `fault.clone()` to keep a
named site for another poll and `move fault` on its last use. Only the
metadata changes hands. You can close the task and still move the original
error out of the result.

```blood
let outcome: Result<Option<u64>, Crack> = task.poll_report(
    venogram.site(.Error, "press", "crack"),
    { (reason: Crack) -> Vec<venogram.Field> => [venogram.field("code", .Unsigned(reason.code))] },
) { turn, _ctx => inspect_tile(mut turn) }
```

A step that declares a concrete failure can return `try inspect_tile(mut turn)`
to capture it as data. A nested `ctx.child` scope ends before its failure
reaches the mapper. Bind the task itself as a child to report under that
child. Explicit `ctx.event_lazy` calls are independent; avoid emitting the
same failure twice. Ordinary logging keeps its ambient provider. Close the
task once, including after failure.

## Take an owned path in a subscriber

Feed every lifecycle and event record to the same adapter once. For example,
a subscriber can use this body in `observe` with a borrowed `adapter`:

```blood
let .Some(snapshot) = adapter.capture(record) else { return }
for frame in snapshot.path {
    inspect_span(frame.record, frame.follows, frame.omitted)
}
inspect_event(snapshot.event)
```

Here `inspect_span` and `inspect_event` are application callbacks. The
snapshot owns the original event and up to 32 spans in root-to-leaf order.
Span records keep their opening identity and latest typed fields. Bytes,
errors and empty values retain their variants. Each frame stores the first
32 causal IDs in observation order and counts further links in `omitted`.
Links never change parenting or keep a span alive. Field sizes are caller
controlled. The registry lock is released before inspection or delivery.

`capture` returns `.None` for lifecycle records and unresolved or overlong
paths. A root event has an empty path. Closed ancestors remain visible only
through existing descendants. Raw capture does not count a delivery.
`Subscriber.Log` continues to omit links and count them in `links_omitted`.
Use a single lifecycle observer per span so each open and close is seen once.
