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
Repeated keys keep their last value. Metadata names are reserved when
flattening, `message` belongs to the event and `name` belongs to each span.
Nonfinite floats become JSON null.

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
