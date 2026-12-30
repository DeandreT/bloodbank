# pathotype

Define typed failures in Blood 0.0.27. Derive messages, retain causes, and
choose which details to show at the boundary of an application. The library
uses only the standard library.

## Inspect a trace before rendering

The [standalone example](../../examples/pathotype/trace_tests.blood)
borrows a trace through a transparent `ReadError`. `LoadError` copies a
recorded trace or captures one when the source has none. The source keeps
its original trace or `None`. Only rendering `cannot load: read failed`
calls the message formatter.

Run both cases from the repository root with Blood 0.0.27. This installs
the checked-out commit into a temporary package:

```sh
(
set -eu
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cp examples/pathotype/trace_tests.blood "$work/"
cat > "$work/package.blood" <<EOF
Package {
    name: "trace_example"
    toolchain: "0.0.27"
    src: "."
    caps: []
    deps: [Dep { name: "pathotype", source: .Git { url: "file://$(git rev-parse --path-format=absolute --git-common-dir)", rev: "$(git rev-parse HEAD)", path: "libraries/pathotype" }, caps: [] }]
}
EOF
cd "$work"
blood pkg lock
blood test
)
```

## A typed failure boundary

```blood
namespace tickets

@derive(pathotype.Error)
@pathotype.Error(message: "seat {seat} is reserved")
pub struct Occupied {
    pub seat: u64,
}

@derive(pathotype.Error, pathotype.Display, pathotype.Convert)
pub enum BookingFault {
    @pathotype.Error(message: "cannot book", convert)
    Conflict(Occupied),
    @pathotype.Error(message: "{0} guests exceed capacity {1}")
    Capacity(u64, u64),
    @pathotype.Error(message: "sales have ended")
    Closed,
}

pub fn reserve(seat: u64) fails { Occupied } {
    if seat == 12 { fail Occupied { seat } }
}

pub fn book(seat: u64, guests: u64) fails { BookingFault } {
    if guests > 4 { fail .Capacity(guests, 4) }
    reserve(seat) catch { e => fail BookingFault.from_source(move e) }
}

test "inspect the original seat after rendering" {
    let result: Result<(), BookingFault> = try book(12, 2)
    let .Err(e) = result else { fail NotFound {} }
    let r = pathotype.Error.report(e)
    assert "$e" == "cannot book"
    assert r.current.tag == "BookingFault.Conflict"
    assert r.chain(": ") == "cannot book: seat 12 is reserved"
    let .Conflict(cause) = e else { fail NotFound {} }
    assert cause.seat == 12
}
```

`Error.report` borrows the error and returns an owned `Report`. The application
keeps the typed value and can match or move its fields. `pathotype.display(e)`
returns the outer message. Derived errors skip hidden causes during display.
Transparent wrappers delegate display to their source. A plain source
placeholder reuses the source message, even when repeated in the template.
Handwritten `Error` implementations use the current report message by default
and can override `outer_message` to avoid building a report for display.
Add `pathotype.Display` to generate `std.Show` on a concrete type for `"$e"`.
Omit it if you implement `Show` yourself.

## Messages and sources

Put `@pathotype.Error(message: "...")` on a struct or on each enum variant.
Without a message the tag is the short type name, with `.Variant` for enums.

| Template | Meaning |
| --- | --- |
| `{seat}` | Named field |
| `{0}` | Field at zero-based declaration index, including a named field |
| `{name:?}` or `{0:?}` | Quote and escape strings; use `Show` for other values |
| `{code:04x}` or `{0:08X}` | Lowercase or uppercase `u64` hexadecimal with a minimum of 4 or 8 digits |
| `{{` and `}}` | Literal braces |

The deriver validates field references and braces before generating Blood
expressions. Hexadecimal widths range from 1 to 16; larger values retain all
digits. A required source in a plain placeholder uses its error message.
Other plain fields use `Show`. For a computed field, `Formatted<T>` keeps
the original value and calls a pure, noncapturing `fn(T) -> str` on demand:

```blood
priv fn guest_count(names: Vec<str>) -> str {
    "${names.len()} guests"
}

@derive(pathotype.Error)
@pathotype.Error(message: "{code:04x}: {roster}")
pub struct GroupFault {
    pub code: u64,
    pub roster: pathotype.Formatted<Vec<str>>,
}

test "compute the count without listing names" {
    let fault = GroupFault {
        code: 31,
        roster: pathotype.Formatted<Vec<str>> { value: ["A", "B"], format: guest_count },
    }
    assert pathotype.display(fault) == "001f: 2 guests"
}
```

For a message that depends on several fields, mark the struct or individual
variant `computed` and implement `pathotype.Message`. The method borrows the
whole error and returns an owned string. It runs only for marked cases.
Other variants keep their templates. A computed case cannot also specify
`message` or `transparent`. Keep formatting free of service calls and
failures, and avoid calling `display` on the same error inside `message`.

```blood
@deriver(pathotype.derive_source, attr_owner: pathotype.Error, uses: [std.Option])
priv trait SeatInspection {
    fn source(x: Self) -> Option<view Occupied> from { x }
}

@derive(pathotype.Error, SeatInspection)
pub enum BatchFault {
    @pathotype.Error(computed)
    Paused { done: u64, total: u64, source: Option<Occupied> },
    @pathotype.Error(message: "cancelled")
    Cancelled,
}

impl pathotype.Message for BatchFault {
    fn message(x: Self) -> str {
        let .Paused { done, total, .. } = x else { return "cancelled" }
        if done >= total { return "complete" }
        "${total - done} remaining"
    }
}

test "inspect the seat while keeping a display snapshot" {
    let e: BatchFault = .Paused {
        done: 2, total: 5, source: .Some(Occupied { seat: 12 }),
    }
    let snapshot = pathotype.Error.report(e)
    let .Some(occupied) = SeatInspection.source(e) else { fail NotFound {} }
    assert occupied.seat == 12
    e = .Paused { done: 5, total: 5, source: .None }
    assert pathotype.display(e) == "complete"
    assert SeatInspection.source(e).is_none()
    assert snapshot.chain(": ") == "3 remaining: seat 12 is reserved"
}
```

## Inspecting the immediate source

`derive_source` reads the original error without formatting it. Declare a
local trait as above with one `source` method. The `from { x }` clause ties
the result to the error. Finish using the view before mutating or moving
the error. Missing optional causes and cases without a source return `.None`.
A transparent wrapper delegates to the inner error, which must implement
the same inspection trait.

Use `Option<view T>` when every direct cause has type `T`. For different
types, declare a concrete choice enum with one case per source-bearing
variant and a `cause` view in each. For example, the `TicketFault` below
can add `TicketInspection` to its `@derive` list with these declarations:

```blood
@derive(Copy)
priv enum TicketSource {
    Seat { cause: view Occupied },
    Desk { cause: view DeskClosed },
}

@deriver(pathotype.derive_source, attr_owner: pathotype.Error, uses: [std.Option])
priv trait TicketInspection {
    fn source(x: Self) -> Option<TicketSource> from { x }
}
```

Use the case name `Source` for a nontransparent struct. The generated
method selects cases by declaration, even when messages coincide. A
`Report` remains an independent snapshot of the messages, tags and traces.

## Source and trace fields

* A field named `source` or marked `@pathotype.Error(source)` supplies the
  cause. On a struct or variant, `source` selects its sole non-trace field.
  An `Option<E>` with `E: pathotype.Error` adds a frame only when present.
* `convert` implies `source`. Mark one variant per distinct source type.
  `?` propagates a declared failure; use `catch` to change the type.
* `transparent` requires one non-optional source and no message. The report,
  tag, trace and chain pass through unchanged. This also works on a struct
  with a private field:

```blood
@derive(pathotype.Error, pathotype.Display, pathotype.Convert)
@pathotype.Error(transparent, convert)
pub struct ReservationFault {
    priv detail: BookingFault,
}
```

`Report.at(0)` lends the current frame, `source()` the immediate cause, and
`root()` the innermost frame. `at` returns `.None` past the root. `chain`
joins messages from the outside in. `Report.context(move r, tag, message)`
adds a frame to an owned report. Reports contain display data; keep the
original error for typed access. Avoid interpolating sensitive fields.

## Multiple causes

`pathotype.Convert` generates `T.Cause`, a typed enum with a named
constructor for each marked variant. `T.from_cause` consumes that choice.
Marking the same source type twice fails derivation and identifies both
variants. Unmarked variants may reuse any type.

For direct calls that stay stable when variants move, opt in with a local
marker trait. Blood requires generated function names in the marker's
`outputs`. List one per `convert` variant in alphabetical order. The same
marker can serve several enums with the same set of constructor names.

```blood
@derive(pathotype.Error)
@pathotype.Error(message: "desk {name} closed")
pub struct DeskClosed {
    pub name: str,
}

@deriver(
    pathotype.derive_constructors,
    attr_owner: pathotype.Error,
    outputs: ["fn {T}.from_desk", "fn {T}.from_seat"],
    uses: [pathotype.Trace, pathotype.Backtrace, pathotype.trace_for],
)
priv trait TicketConstructors {}

@derive(pathotype.Error, pathotype.Convert, TicketConstructors)
pub enum TicketFault {
    @pathotype.Error(message: "seat unavailable", convert)
    Seat(Occupied),
    @pathotype.Error(transparent, convert)
    Desk { source: DeskClosed },
}

test "choose a cause and recover its fields" {
    let seat = TicketFault.Cause.Seat { cause: Occupied { seat: 12 } }
    let first = TicketFault.from_cause(move seat)
    assert pathotype.display(first) == "seat unavailable"
    let second = TicketFault.from_cause(.Desk { cause: DeskClosed { name: "north" } })
    assert pathotype.display(second) == "desk north closed"
    let .Desk { source } = second else { fail NotFound {} }
    assert source.name == "north"
}

test "construct directly from each source" {
    let cause = DeskClosed { name: "east" }
    let desk = TicketFault.from_desk(move cause)
    assert pathotype.display(desk) == "desk east closed"
    let seat = TicketFault.from_seat(Occupied { seat: 7 })
    let .Seat(inner) = seat else { fail NotFound {} }
    assert inner.seat == 7
}
```

`derive_constructors` emits `from_` followed by the variant name in
`std.text.camel_case(name, '_')` form. For example, `BadSeat` yields
`from_bad_seat`. The suffix must start with a lowercase ASCII letter and
contain only lowercase ASCII letters, digits and single separating underscores.
Duplicate names, `from_source`, `from_cause`, and duplicate source types
fail derivation. Keep the marker's output list in sync when adding or
renaming marked variants. Each direct function takes ownership of its
source and needs `pathotype.Trace` only if its own variant has a required
trace. Leave the marker off for the standard `Convert` API alone.

`T.from_source(move cause)` accepts the first marked source in declaration
order. Use `from_cause` to make the selection independent of variant order.
For a struct the generated choice is `T.Cause.Source { cause: ... }`.
Reserve the names `Cause`, `from_cause` and `from_source` on deriving types.
Use ordinary constructors for additional context fields.

## Traces

A `pathotype.Backtrace` field stores application-defined sites, innermost
first. You can also mark the field with `@pathotype.Error(trace)`. A generated
conversion copies the nearest available trace into a required named trace
field. If none exists it calls `pathotype.Trace.capture()` once. A field with
a default uses that default. `from_cause` needs `pathotype.Trace` if any
choice has a required trace; `from_source` needs it only for its own input.
The application supplies capture logic, including access to platform facilities.

```blood
@derive(pathotype.Error, pathotype.Convert)
@pathotype.Error(message: "checkout failed", convert)
pub struct CheckoutFault {
    pub source: BookingFault,
    pub trace: pathotype.Backtrace,
}

priv layer CheckoutTrace: pathotype.Trace {
    fn capture() -> pathotype.Backtrace {
        pathotype.Backtrace { sites: ["checkout", "ticket desk"] }
    }
}

test "capture at the boundary" {
    let cause: BookingFault = .Closed
    let fault = provide { CheckoutTrace } {
        CheckoutFault.from_source(move cause)
    }
    assert fault.trace.sites[0] == "checkout"
}
```

`Report.backtrace()` returns the nearest trace, searching inward when the
outer frame has none. Each frame retains its own trace. Rendering never
invokes the capture service.

### Borrowing a trace

Derive `pathotype.TraceView` alongside `pathotype.Error` to inspect a trace
without building a report. A local `Backtrace` wins, even with empty sites.
Otherwise the lookup follows the source, including transparent wrappers,
and stops at an absent optional source or a leaf. Each source reached this
way needs `TraceView`. Keep the error alive while using the borrowed trace.

```blood
@derive(pathotype.Error, pathotype.TraceView)
@pathotype.Error(message: "offline")
pub struct Offline {
    pub trace: pathotype.Backtrace,
}

@derive(pathotype.Error, pathotype.TraceView, pathotype.Convert)
@pathotype.Error(message: "queue stopped", convert, forward_trace)
pub struct Stopped {
    pub source: Offline,
    pub trace: pathotype.Backtrace,
}

test "read the stored site" {
    let fault = Offline { trace: pathotype.Backtrace { sites: ["relay"] } }
    let .Some(trace) = pathotype.TraceView.trace_view(fault) else { fail NotFound {} }
    assert trace.sites[0] == "relay"
}
```

`forward_trace` belongs on a converting struct or variant with a required
trace. The constructor needs `Trace`, copies the nearest source sites before
moving the cause, and captures once on a miss. The cause must implement
`TraceView`. Custom named constructor markers must also list
`pathotype.forward_or_capture` in `uses` for these cases. Unmarked conversions
keep their report-based lookup. Keep chains finite and bounded in depth.

## Generic fields

Blood 0.0.27 requires an `Error` bound to the type parameters of a generic
`@derive(pathotype.Error)`. This fits a generic cause such as
`BatchFault<E: pathotype.Error + Discard>`. For a value used only in the
message, implement the trait with the narrower `Show` bound:

```blood
pub struct OutOfRange<T: Show + Discard> {
    pub value: T,
}

impl<T: Show> pathotype.Error for OutOfRange<T> {
    fn report(x: Self) -> pathotype.Report {
        pathotype.Report.new("OutOfRange", "unexpected value: ${x.value}")
    }
}
```

This accepts `OutOfRange<str>` and `OutOfRange<u64>`. A concrete struct
can use `@derive(pathotype.Error)` directly with these display fields.

For an item and a cause, call `Report.with_item` from an explicit `Error`
implementation. The prefix is literal text. The adapter displays the item
and adds one outer frame to the cause's report.

```blood
@derive(Copy)
pub struct Rejected<T: Show + Discard, E: pathotype.Error + Discard> {
    pub item: T,
    pub source: E,
}

impl<T: Show, E: pathotype.Error> pathotype.Error for Rejected<T, E> {
    fn report(x: Self) -> pathotype.Report {
        pathotype.Report.with_item("Rejected", "item ", x.item, x.source)
    }
}
```

Only the item needs `Show`. Only the cause needs `Error`. The outer tag
comes from the caller. This adapter does not change generic derive bounds.

## Scope

Use non-linear structs and enums. Template holes accept names and indices
with optional `:?`, `:0Nx` or `:0NX`; computations belong in Blood functions. `Display` and
`Convert` generate concrete declarations. For generic payloads, declare
the required bounds and use `pathotype.display`. Reporting materializes
the chain, so avoid unbounded recursively nested failures.

See [error_tests.blood](error_tests.blood) for a complete three-boundary
example and [template_tests.blood](template_tests.blood) for diagnostics.
Run `blood test` from the package root.

MIT licensed.
