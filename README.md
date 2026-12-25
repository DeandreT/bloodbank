# pathotype

Define typed failures in Blood 0.0.23. Derive messages, retain causes, and
choose which details to show at the boundary of an application. The library
uses only the standard library.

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
returns the outer message. Add `pathotype.Display` to generate `std.Show` on a
concrete type for `"$e"`. Omit it if you implement `Show` yourself.

## Messages and sources

Put `@pathotype.Error(message: "...")` on a struct or on each enum variant.
Without a message the tag is the short type name, with `.Variant` for enums.

| Template | Meaning |
| --- | --- |
| `{seat}` | Named field |
| `{0}` | Field at zero-based declaration index, including a named field |
| `{name:?}` or `{0:?}` | Quote and escape strings; use `Show` for other values |
| `{{` and `}}` | Literal braces |

The deriver validates field references and braces before generating Blood
expressions. Only interpolated fields need `Show`. A required source in a
plain placeholder uses its error message. Use a custom `Show` on a field to
format a domain value, or implement `Error` for computed messages:

```blood
pub struct Interval {
    pub start: u64,
    pub finish: u64,
}

impl pathotype.Error for Interval {
    fn report(x: Self) -> pathotype.Report from {} {
        let distance = if x.start > x.finish { x.start - x.finish } else { 0 }
        pathotype.Report.new("Interval", "start is $distance ticks late")
    }
}
```

* A field named `source` or marked `@pathotype.Error(source)` supplies the
  cause. On a struct or variant, `source` selects its sole non-trace field.
  An `Option<E>` with `E: pathotype.Error` adds a frame only when present.
* `convert` implies `source`. Derive `pathotype.Convert` to emit
  `T.from_source(move cause)`. Select one conversion per type. Use ordinary
  variant constructors for additional inputs or context fields. `?` propagates
  a declared failure; use `catch` to change the type.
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

## Traces

A `pathotype.Backtrace` field stores application-defined sites, innermost
first. You can also mark the field with `@pathotype.Error(trace)`. A generated
conversion fills a required named trace via `needs { pathotype.Trace }`.
A field with a default uses that default. The application supplies capture
logic, including any access to platform facilities.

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

## Generic fields

Blood 0.0.23 adds an `Error` bound to the type parameters of a generic
`@derive(pathotype.Error)`. This fits a generic cause such as
`BatchFault<E: pathotype.Error + Discard>`. For a value used only in the
message, implement the trait with the narrower `Show` bound:

```blood
pub struct OutOfRange<T: Show + Discard> {
    pub value: T,
}

impl<T: Show> pathotype.Error for OutOfRange<T> {
    fn report(x: Self) -> pathotype.Report from {} {
        pathotype.Report.new("OutOfRange", "unexpected value: ${x.value}")
    }
}
```

This accepts `OutOfRange<str>` and `OutOfRange<u64>`. A concrete struct
can use `@derive(pathotype.Error)` directly with these display fields.

## Scope

Use non-linear structs and enums. Template holes accept names and indices
with optional `:?`; computations belong in Blood functions. `Display` and
`Convert` generate concrete declarations. For generic payloads, declare
the required bounds and use `pathotype.display`. Reporting materializes
the chain, so avoid unbounded recursively nested failures.

See [error_tests.blood](error_tests.blood) for a complete three-boundary
example and [template_tests.blood](template_tests.blood) for diagnostics.
Run `blood test` from the package root.

MIT licensed.
