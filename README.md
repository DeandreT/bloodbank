# Venogram

Venogram records structured events and the lifetimes of related operations.
It uses Blood 0.0.23 and the standard library. Application code chooses a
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

## Connect a sink

An application can implement the two operations directly. This example sends
event names to a configured `std.Log` layer; a structured sink can consume
`record.fields`, `record.id`, `record.parent` and each lifecycle action.

```blood
pub layer Events: venogram.Subscriber needs { std.Log } {
    fn enabled(kind: venogram.Kind, metadata: venogram.Metadata) -> bool {
        kind == .Event && std.Log.enabled(metadata.level, metadata.target)
    }
    fn observe(record: venogram.Record) {
        let meta = record.metadata.clone()
        std.Log.log(meta.level, meta.target, meta.name)
    }
}
```

Provide `Events` alongside `venogram.Context.Local` and your log provider.
Use `Subscriber.Silent` to suppress diagnostics in a nested scope. Subscriber
operations are synchronous and infallible; avoid routing observations back
into the same subscriber.
