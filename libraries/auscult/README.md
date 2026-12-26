# auscult

Route Blood `std.Log` events and spans to independently filtered human and JSON
outputs. Requires Blood 0.0.23 and its standard library.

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
