# bloodfilm

Blood 0.0.23 error reports. Keep an owned cause, add context at each operation
and choose how much to show at the boundary. The package uses only `std` and
requires no host capabilities.

## Stop on a failed precondition

```blood
pub fn select_portion(count: u64, move name: Option<str>) -> str fails { bloodfilm.Error } {
    bloodfilm.ensure(count > 0, { => "invalid portion count: $count" })?
    let label = bloodfilm.require(move name, { => "missing label" })?
    if label.is_empty() { fail bloodfilm.Error.new("empty label") }
    "$label × $count"
}

pub fn order(move label: Option<str>) -> str fails { bloodfilm.Error } {
    let item: Result<str, bloodfilm.Error> = try select_portion(2, move label)
    bloodfilm.propagate(move item, { => "creating order" })?
}
```

`ensure`, `require` and `propagate` call their builders only on failure.
`require` starts a report with the supplied message as its only cause.
`propagate` adds one context to the existing `Error.report`. For an unconditional
exit, use `bloodfilm.bail("out of stock")?` or `fail bloodfilm.Error.new(text)`.

## Keep application data through recovery

```blood
@derive(Copy, Show)
pub struct BadRow { pub line: u64 }

pub fn decode(line: u64) -> str fails { BadRow } {
    if line == 0 { fail BadRow { line } }
    "entry $line"
}

pub fn load(line: u64) -> Result<str, bloodfilm.Report<BadRow>> {
    let raw: Result<str, BadRow> = try decode(line)
    let parsed = bloodfilm.with_context(move raw) { cause =>
        "decoding line ${cause.line}"
    }
    bloodfilm.annotate(move parsed) { "loading ledger" }
}
```

`context(move raw, text)` accepts an eager message. `with_context` borrows
the cause for the builder. Use `annotate` on an existing report to keep one
chain. `or_report(move optional) { BadRow { line: 0 } }` creates a typed
cause on absence. An application can also use a concrete failure struct with
a `pub report: bloodfilm.Report<BadRow>` field in its own `fails` signatures.

`Report.new` stores the original value. `root_cause()` borrows it, `root`
allows edits, and `into_root()` consumes the report. For conditional recovery,
`r.take_if { cause => cause.line == 0 }` returns the root on success or
the whole report on a miss. Use a domain enum for heterogeneous errors and
`typed_context` to retain another variant. `context_at(i)` borrows a
`Frame.Text` or `Frame.Typed`, starting with the outermost context at zero.
The root is separate and always present. `len()` includes it.

## Render at the boundary

```blood
let r = bloodfilm.message("seal missing").context("checking jar").context("packing")
let summary = "$r"
let detail = r.alternate()
let log = r.diagnostic()
```

`summary` is `packing`, `detail` is `packing: checking jar: seal missing`,
and `log` contains:

```text
packing

Caused by:
   0: checking jar
   1: seal missing
```

`chain()` returns an owned `Vec<str>` with the outermost message first and
the root last. `structure()` quotes each rendered field separately. Rendering
typed values requires `std.Show`. Define a custom implementation to control
which fields may appear in output.

`r.attach("batch", "17")` adds a note at the current depth (root = 0).
`attachments()` borrows notes in insertion order and preserves duplicate
labels. Notes and stack text appear in `diagnostic()` and `structure()`.
Treat both as potentially sensitive.

Blood 0.0.23 has no public stack collector in `std`. Supply one with
`r.capture() { host_trace() }`, returning `Option<str>`. `None` leaves the
report eligible for a later attempt. The first successful capture wins.
`backtrace()` borrows the stored option.

`r.into_boxed()` moves everything into `Box<Report<E>>`.
`bloodfilm.from_boxed(move slot)?` restores the report or fails with
`NotFound` if the caller already took the contents. To retain only the
original value in a new box, use `Box.new(r.into_root())`.
