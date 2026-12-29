# auscult

Route Blood `std.Log` events and spans to independently filtered human and JSON
outputs. Requires Blood 0.0.26 and its standard library.

Use this standalone `package.blood` for the console example:

```blood
Package {
    name: "hangar"
    toolchain: "0.0.26"
    src: "."
    caps: [.Clock, .Env, .Stdio]
    deps: [
        Dep {
            name: "auscult"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be"
                path: "libraries/auscult"
            }
            caps: [.Clock, .Env, .Stdio]
        }
    ]
}
```

At runtime, `Subscriber` reads the clock even when timestamps are hidden.
`Console` uses `std.sys.Stdio`, and environment filters use `std.sys.Env`.
Auscult uses `.Scheduler` only in tests.

## Wire the application

```blood
pub fn main() fails { auscult.FilterError, auscult.RegistrationError } {
    let registry = auscult.Registry.new()
    defer auscult.Registry.close(move registry)
    let config = auscult.Config.new()
    config.add("stderr", auscult.Filter.at(.Warn), auscult.Format { timestamp: false })
    config.add("stdout", auscult.Filter.parse("warn,hangar=debug")?,
        auscult.Format { style: .Json, ids: true })
    registry.install(config)?
    provide { std.sys.Host, auscult.Console, auscult.Subscriber(registry) } {
        let span = std.Log.span_at(.Info, "hangar", .None, "inspection", [.Uint("bay", 6)])
        defer std.log.Span.end(move span)
        std.Log.log(.Debug, "hangar.door", "opened", [.Bool("manual", false)])
        std.Log.log(.Warn, "tower", "delay", [.Uint("minutes", 7)])
    }
}
```

The first event goes to stdout. The warning goes to both streams. The stderr
line reads `WARN tower: delay minutes=7` because its filter excludes the info
span. `Console` sends channel `stdout` to standard output and all other channels
to standard error. A failed stdout write produces a diagnostic on stderr.

Application helpers only need `needs { std.Log }`. Put a single registry at
the root to share policy across jobs. Concurrent `install` calls on that
registry admit one winner; subsequent calls fail with `.AlreadyInstalled`.
Separate registries are independent. Providing a subscriber scopes its use to
the block. End spans inside the provider that opened them.

## Filter and reload

`Config.new()` accepts every level and starts with no outputs. An event must
pass both `config.filter` and the filter of each receiving output.

| Directive | Effect |
| --- | --- |
| `warn,hangar=debug` | Warnings everywhere, debug and above under the `hangar` prefix |
| `off,hangar.door` | All levels for the door prefix only |
| `warn,hangar[inspection{bay=6}]=trace` | Trace inside a matching inspection, including other event targets |
| `[{manual,mode="test"}]=debug` | Require both a `manual` field and a literal `mode` value |

Use `off`, `error`, `warn`, `info`, `debug`, `trace` or `0` through `5`.
Levels ignore ASCII case. Targets match case-sensitive prefixes. Identifiers
accept ASCII letters, digits, `_`, `.`, `-` and `:`. Predicates compare encoded
scalar literals exactly. Quote strings with JSON syntax; `]` terminates a span
selector. The rule with the most span and field conditions wins, then the
longest prefix, then the latest rule. Bare targets enable trace. Unmatched
targets stay silent. Empty specifications default to error.

`Filter.parse` rejects a malformed directive; `Filter.lossy` skips invalid
entries and takes an optional fallback level. `Filter.from_env()` reads
`AUSCULT_LOG` strictly, or accepts a variable name. `Filter.env_lossy()` handles
an unset variable like empty input. Both require `std.sys.Env`.

```blood
pub fn refresh(registry: auscult.Registry)
    needs { std.sys.Env } fails { auscult.FilterError, auscult.RegistrationError } {
    let filter = auscult.Filter.from_env("FLIGHT_LEVELS")?
    let .Some(config) = registry.configuration() else { fail .Uninitialized }
    config.filter = filter
    registry.reload(config)?
}
```

`registry.refilter("info,hangar=trace")?` changes only the global filter.
Parsing completes before replacement. A failed reload leaves the old policy
in place. Each emission uses one configuration snapshot. Earlier deliveries
can finish after a reload. `std.Log.enabled` is conservative for dynamic
rules; final selection happens with the fields and scope available.

## Context and formatting

`registry.scope()` returns owned frames from root to current job-local span.
Pass a `SpanContext` to `scope` or `lookup` to inspect explicit ancestry.
Pass `span.context()` to `std.Log.span_at` or `std.Log.log` to propagate
context to another job. `registry.record(ctx, fields)` updates active fields
and returns false for closed or missing spans. Closed parents remain available
until their last child closes. The default `max_spans` is 1,024 retained
frames; `dropped_spans()` counts capacity refusals. IDs are local to the
process. Explicit parents supply the trace ID and sampling flags.

`Format` defaults to `.Human` with RFC 3339 time, level, target and scope.
`.Compact` omits span fields; `.Pretty` puts each span on its own line.
`Format.terminal()` enables ANSI unless `NO_COLOR` is nonempty. Set
`timestamp`, `level`, `target`, `thread`, `ids` and `ansi` directly to choose
metadata. `lifecycle` adds `enter` and `close` records, including elapsed
nanoseconds and outcome on close.

`.Json` emits one object per record, without ANSI. `current` includes `span`;
`ancestors` includes the complete visible `spans` array. Both default to true.
Event values appear under `fields`; `flatten` moves them to the top level.
Repeated application keys keep their last value. Nonfinite floats become JSON
null. The event message and span name keep their original keys. User attributes
that would occupy those keys gain one leading `~`, as do existing chains of
`~` ending in those keys. For example `message`, `~message` and `~~message`
become `~message`, `~~message` and `~~~message`. `~other` stays unchanged.

| Placement | Reserved keys |
| --- | --- |
| `.Nested` (inside `fields`) | `message` |
| `.Flat` (top level) | `message`, `level`, `timestamp`, `target`, `span`, `spans`, `trace_id`, `span_id`, `thread_id` |
| `.Span` (inside each span) | `name` |

The mapping stays stable when optional metadata is hidden. Use `json_key`
to look up a user field or `attribute_key` to decode a key in the appropriate
object. The latter returns `.None` for reserved metadata. For example, given
`std.Log.info("sample", [.Str("message", "observed"), .Uint("~message", 7)])`,
the nested `fields` object contains:

```json
{"message":"sample","~message":"observed","~~message":7}
```

## Structured observations and explicit roots

Use `Observed` in place of `Subscriber` to inspect each selected destination
before formatting. The observer runs after filtering and outside the registry
mutex. It receives the original attribute keys and the visible span path.
`Attribute.encoded()` returns a JSON scalar. Treat observers as trusted:
formatting switches such as `current` and `ancestors` only affect rendered
text. Avoid logging recursively through the same provider.

```blood
pub layer Audit: auscult.Observer needs { std.sys.Stdio } {
    fn observe(channel: str, event: auscult.Event) {
        if event.lifecycle {
            std.sys.Stdio.eprintln("$channel: ${event.message}")
        }
    }
}
```

Provide `Audit` and `auscult.Observed(registry, .Ambient)` alongside
`auscult.Console` and `std.sys.Host`. Enable `lifecycle` for the destinations
that should receive `enter` and `close`. Plain `record` updates later snapshots
silently. Each event uses one policy snapshot,
even if an observer reloads it before the next destination runs.

For producers that supply their own ancestry, provide
`auscult.Ignore, auscult.Observed(registry, .Root)` to skip callbacks and
disable implicit parenting. A missing context means root for both events and
spans in this mode. Pass `span.context()` explicitly to attach a child:

```blood
pub fn dispatch() needs { std.Log } {
    let span = std.Log.span("job")
    defer std.log.Span.end(move span)
    std.Log.info("scheduler")
    std.Log.log(.Info, "queue", "started", [], span.context())
}
```

With `.Root`, only `started` belongs to `job`. `.Ambient` keeps the usual
job-local fallback. Both modes honor explicit contexts. Registry lookup and
`scope()` retain their existing job-local semantics.

## Observe a span update immediately

Call `registry.record_observed(ctx, fields)` with an `UpdateObserver` to
deliver a typed change without emitting a log event. This works with either
`Subscriber` or `Observed`. For example, an application can report the
latest progress directly to its console:

```blood
pub layer Progress: auscult.UpdateObserver needs { std.sys.Stdio } {
    fn on_record(destination: auscult.Destination, update: auscult.Update) {
        for attr in update.changed {
            if attr.key != "progress" { continue }
            if attr.value() is .Uint(n) {
                std.sys.Stdio.eprintln("${destination.channel}: $n")
            }
        }
    }
}

pub fn main() fails { auscult.FilterError, auscult.RegistrationError } {
    let registry = auscult.Registry.new()
    defer auscult.Registry.close(move registry)
    let config = auscult.Config.new()
    config.add("working", auscult.Filter.parse("off,[job{progress=1}]=info")?,
        auscult.Format {})
    registry.install(config)?
    provide { std.sys.Host, auscult.Console, auscult.Subscriber(registry), Progress } {
        let span = std.Log.span("job", [.Uint("progress", 0)])
        defer std.log.Span.end(move span)
        if span.context() is .Some(ctx) {
            if !registry.record_observed(ctx, [.Uint("progress", 1)]) {
                std.sys.Stdio.eprintln("progress update declined")
            }
        }
    }
}
```

The registry evaluates the proposed **merged** frame and its own ancestry
under the global filter and each output filter. A missing or closed span,
a global rejection, or no matching outputs returns `false` without changing
any field or calling the observer. Use `record` when fields should advance
even if no output currently accepts them.

An accepted batch returns `true`. The last value for each key wins.
`update.frame` holds the committed snapshot; `update.changed` holds only
new or changed attributes in frame order. `Attribute.value()` returns
`.Str`, `.Bool`, `.Int`, `.Uint` or `.Float`. A type change counts even
when the JSON digits agree. Floats compare by bit pattern. An accepted
empty or unchanged batch produces no callback.

The registry releases its lock before calling `on_record` once per selected
output in configuration order. `destination.index` is zero-based and
distinguishes outputs with identical `channel` names. A callback may call
`lookup` or reload the configuration. Later callbacks in the batch keep the
original snapshot and selection, even if a live lookup now differs. Concurrent
batches can interleave. `Format.lifecycle` only controls rendered lifecycle
records. The registry never sends an update to `Writer` or `Observer`.
Only explicit `record_observed` calls trigger this service; updates made
outside the registry cannot be inferred from a later event.

## Visit a live span more than once

`Registry.park` removes a span's initial ambient activation while keeping
its context, parent and layer values alive. Use `in_scope` for each turn of
work. Both operations run on the job that opened the span. For example,
with a configured registry and an ambient logging provider:

```blood
pub layer Turns: auscult.ScopeObserver needs { std.sys.Stdio } {
    fn on_enter(destination: auscult.Destination, frame: auscult.Frame) {
        std.sys.Stdio.eprintln("start ${destination.index} ${frame.name}")
    }
    fn on_exit(destination: auscult.Destination, frame: auscult.Frame) {
        std.sys.Stdio.eprintln("stop ${destination.index} ${frame.name}")
    }
}

pub fn run(registry: auscult.Registry) needs { std.Log, std.sys.Stdio } {
    let span = std.Log.span("batch")
    defer std.log.Span.end(move span)
    let .Some(ctx) = span.context() else { return }
    if !registry.park(ctx) { return }
    provide { Turns } {
        for turn in 0..2 {
            let _ = registry.in_scope(ctx, || -> u64 {
                std.Log.info("working", [.Uint("turn", turn)])
                turn
            })
            std.Log.info("scheduler")
        }
    }
}
```

A visit makes the span current, calls `on_enter` in output order, runs the
body, restores the previous activation and calls `on_exit` in reverse order.
The scheduler record therefore sees the surrounding scope. Nested visits,
including visits to the same span, each get a pair. Opening a child inside
a visit uses the visited span as its ambient parent. Existing parent links,
explicit contexts and `.Root` routing stay unchanged. End children inside
the body and keep the visited span open through exit.

`park` succeeds once per span, outside its visits. You may visit an unparked
span too; exit restores its original activation. Missing, foreign-job and
closed spans reject parking and return `.None` from `in_scope` without
running the body. A valid visit returns `.Some(result)` or propagates the
body's failure after cleanup. This covers ordinary return and typed failure;
there is no recovery guarantee for a process abort.

Global and destination filters select callbacks at entry using the frame and
its ancestry. Even with no matches the body runs. Each exit receives the same
frame snapshot and destination index and channel as entry. Callbacks run
outside the registry lock and can access live extensions or reload policy.
Events and subsequent visits use the latest policy. Visits themselves write
nothing. `Format.lifecycle` still controls only the independent open-time
`enter` and final `close` records.

## Layer state on spans

Create one `Extension<T>` key per layer and reuse it across the registry's
spans. Two calls to `Extension.new<u64>(registry)` produce independent
counters even for the same span. A copy of a key shares its values.

```blood
pub fn count(registry: auscult.Registry, key: auscult.Extension<u64>,
    ctx: std.log.SpanContext) -> Option<u64> fails { std.Overflow } {
    registry.increment(key, ctx, 1)?
}

pub fn label(registry: auscult.Registry, key: auscult.Extension<str>,
    ctx: std.log.SpanContext) -> Option<str> fails { std.json.Bad } {
    if !key.put(registry, ctx, "east")? { return .None }
    key.get(registry, ctx)?
}
```

Keys belong to the registry that created them. `put` validates a snapshot
before replacing an active span's value. It returns `false` for a foreign
key, a missing span or a closed span. `get` returns an owned copy or `.None`.
For a retained parent, use the parent's context from `registry.scope(child)`
where `child` is `Some(child_context)`. The value remains readable until
the final child releases that parent. Removing a frame frees its values.
Reloading output policy leaves them intact.

Use types that round-trip through `std.Json`. Storage holds private encoded
snapshots; no extension appears in filters, event fields or built-in output.
Encoding and decoding can allocate, and invalid representations can fail
with `std.json.Bad`. Registry capacity limits frames, not the number or size
of values on a frame. Allocate keys once per layer. A separate `get` and
`put` can race; `registry.increment` updates a `u64` atomically, starts at
zero, returns `.None` for an unavailable span or key, and leaves the old
value intact on overflow.

## Custom output formatting

Use `Formatted` with a `Formatter` and an `Observer` (`Ignore` if unused).
Return `.Some(text)` to replace one record or `.None` to keep that output's
built-in format. The writer supplies the final newline. Custom renderers
must escape untrusted text themselves.

```blood
pub layer Brief: auscult.Formatter {
    fn render(destination: auscult.Destination, _format: auscult.Format,
        event: auscult.Event) -> Option<str> {
        if destination.channel != "stderr" { return .None }
        let message = std.json.encode(event.message)
        .Some("${event.level.as_str()}: $message")
    }
}

pub fn main() fails { auscult.RegistrationError } {
    let registry = auscult.Registry.new()
    defer auscult.Registry.close(move registry)
    let config = auscult.Config.new()
    config.add("stderr", auscult.Filter.at(.Warn), auscult.Format {})
    config.add("stdout", auscult.Filter.at(.Info), auscult.Format { style: .Json })
    registry.install(config)?
    provide { std.sys.Host, auscult.Console, auscult.Ignore, Brief,
        auscult.Formatted(registry, .Ambient) } {
        std.Log.warn("low pressure")
    }
}
```

For each selected destination, the observer runs once, then the formatter,
then the writer. A denied event invokes none of them. The formatter receives
the original output index, channel, format and filtered event, including the
timestamp in `event.time`. Each output sees only its accepted span path.
Display switches affect built-in rendering; the formatter decides which
visible fields to include. The registry snapshots all destinations before
calling out. A reentrant lookup, field update or reload cannot change pending
records. Extension lookups read live state separately; a close callback may
already find its frame reclaimed. `Subscriber` and `Observed` retain their
existing wiring and never request a formatter.

## Writers and tests

Implement `auscult.Writer.write(channel: str, text: str)` in a shareable
layer to route records elsewhere. The writer supplies the final newline.
Callbacks run outside the registry lock. `Tee("flight", "copy")` mirrors
one channel when layered over a writer.

```blood
test "capture an event" {
    let registry = auscult.Registry.new()
    defer auscult.Registry.close(move registry)
    let config = auscult.Config.new()
    config.add("flight", auscult.Filter.at(.Info), auscult.Format { timestamp: false })
    registry.install(config)?
    provide { std.sys.Clock.Fixed, auscult.Capture(4), auscult.Subscriber(registry) } {
        std.Log.info("landed")
        let records = auscult.Records.drain()
        assert records.len() == 1
        assert records[0].text == "INFO landed"
    }
}
```

`Capture` keeps the first N deliveries between drains. `Records.dropped()`
reports cumulative overflow. Run the package tests with `blood test`.

## Lazy delivery under one policy

`registry.interest(level, target)` returns `.Denied`, `.Conditional` or
`.Enabled`. The last means at least one output accepts the level and target
regardless of fields. Conditional rules can depend on the event or its scope;
selection may still reject the event. Treat the answer as a hint. Always let
`emit_lazy` check again: it freezes the policy and actual ancestry before it
calls the builder. A reload or field update during construction or dispatch
applies to later events. The builder runs at most once, outside the mutex.
A denied call skips it. The result counts selected records, including any a
bounded writer drops. A supplied context must be live in this registry.

```blood
pub fn report(registry: auscult.Registry, turn: u64) -> u64
    needs { std.sys.Clock, auscult.Writer } {
    provide { auscult.Ignore, auscult.Builtin } {
        return registry.emit_lazy(.Debug, "dock", .Ambient, .None, || -> auscult.Payload {
            auscult.Payload.new("advance", [.Uint("turn", turn)])
        })
    }
}
```

Provide a custom `Observer` and `Formatter` instead of `Ignore` and `Builtin`
when needed. Each selected destination runs observer, formatter and writer
in that order. Ordinary `std.Log` still has separate enable and emit calls.
`refilter` parses strictly before changing the installed global filter.

## Reload during a child visit

Run `blood test reload_tests.blood` from this directory for a
[two-destination example](reload_tests.blood). A batch visits an item twice.
During the first visit, the application raises the summary threshold from
Info to Warn. Both destinations still receive the matching exit callback.
The next visit calls only the detail destination, even after an invalid
filter update.

The warning inside the first visit already uses the new policy. Both
destinations receive its numeric count, but only detail sees the item's
fields. The example also checks that a disabled Trace event skips its
builder and that each visit restores the batch context.

## Import a span across turns

Choose a stable numeric source and a logical ID unique within that source.
`open_source` starts parked. Its parent is either an open imported context
of the same source on the opening job or `.None` for an explicit root.
An installed registry tracks imported spans even when every output is off.
Capacity, duplicate keys (including retained keys), uninstalled registries
and invalid parents yield `.None`. Use the returned context for that lifetime.

```blood
pub fn process(registry: auscult.Registry) -> bool
    needs { std.sys.Clock, auscult.Observer, auscult.Formatter, auscult.Writer, auscult.ScopeObserver } {
    let key = auscult.SourceKey { source: 4, id: 12 }
    let opened = registry.open_source(key, .None, .Info, "dock", "job", [.Uint("step", 1)])
    let .Some(ctx) = opened else { return false }
    let updated = registry.record(ctx, [.Uint("step", 2)])
    let sent = registry.in_scope(ctx, || -> u64 {
        registry.emit_lazy(.Info, "dock", .Ambient, .None, || -> auscult.Payload {
            auscult.Payload.new("ready", [])
        })
    })
    let closed = registry.close_source(ctx, .Ok, [])
    updated && sent.is_some() && closed
}
```

`source_context(key)` resolves only a current open lifetime. Reusing a key
after reclamation assigns a fresh context. Carry the original context with
queued work; a key by itself cannot distinguish delayed work from a new span.
`Frame.source` identifies imported frames in structured snapshots. Built-in
text and JSON keep their existing layout. Use `.Root, .None` to bypass the
current visit. Use `emit_lazy` for validated delivery: standard logging can
accept external contexts unknown to this registry.

Use `record` for silent updates, `record_observed` for filtered changes and
`in_scope` for each turn. Only the opening job can write, enter by context
or close an imported span. Finish once with `close_source` (`.Error` for cancellation).
Closing during open callbacks or visits, including exit callbacks, returns
`false`. A closed parent cannot receive new children or direct reads. Its
final frame remains on live descendants' paths. Read its extension with
`key.get_through(registry, child, parent)` until the final descendant closes.
The direct retained-parent behavior described earlier applies to ordinary
spans. Lifecycle rendering uses current policy once at each open and close;
visits produce no additional lifecycle records. Close each import explicitly.

## Lend a firing to an inspector

Use `lend` on the opening job when another job needs the same parked
import, including its ancestry and extensions. Pass the permit to the
inspector and join it inside the loan. Here the inspector calls `emit_lazy`
directly, using the ambient firing context with its updated temperature.

```blood
pub fn inspect(reg: auscult.Registry) -> bool
    needs { std.tasks.Tasks, std.sys.Clock, auscult.Observer, auscult.Formatter,
        auscult.Writer, auscult.ScopeObserver } {
    let key = auscult.SourceKey { source: 8, id: 2 }
    let .Some(ctx) = reg.open_source(key, .None, .Info, "kiln", "firing",
        [.Uint("heat", 620)]) else { return false }
    let result = reg.lend(ctx, |permit: auscult.VisitPermit| -> bool {
        if !reg.record(ctx, [.Uint("heat", 980)]) { return false }
        let done = false
        scope {
            let inspector = fork {
                reg.visit(permit, || -> bool {
                    reg.emit_lazy(.Info, "kiln", .Ambient, .None, || -> auscult.Payload {
                        auscult.Payload.new("inspect glaze", [])
                    }) > 0
                })
            }
            done = std.tasks.Task.join_ok(move inspector) ?? false
        }
        done
    })
    let closed = reg.close_source(ctx, .Ok, [])
    closed && (result ?? false)
}
```

Only one copy can enter. A pending permit blocks close and expires when
the lending body returns or fails. A visit already underway protects the
span through its last exit callback. Wrong registries, expired permits and
repeat calls return `.None` without running the body. A new span with the
same key gets no rights from an old permit.

`visit` restores the receiver's previous scope on return or typed failure.
Entry and exit use the same selected destinations; events use current
filters. The receiver gains no right to write extensions, record fields,
close the import or use a bare foreign context for delivery.
