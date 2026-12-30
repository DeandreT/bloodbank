# bloodfilm

Blood 0.0.27 error reports. Keep an owned cause, add context at each operation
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

## Compose different cause types

`wrap` adds a typed context of any new type. The result stores earlier
typed values in `Layer.Inner` and the added context in `Layer.Outer`.
Use `from_source` to split an existing wrapper into its own data and an
embedded report. For example, using `BadRow` above:

```blood
@derive(Copy, Show)
pub struct Sheet { pub number: u64 }

pub struct ImportFailure {
    pub sheet: Sheet,
    pub cause: bloodfilm.Report<BadRow>,
}

pub fn split_import(move x: ImportFailure) -> (Sheet, bloodfilm.Report<BadRow>) {
    (x.sheet, move x.cause)
}

pub fn row_of(item: bloodfilm.Layer<BadRow, Sheet>) -> Option<BadRow> {
    if item is .Inner(row) { return .Some(row) }
    .None
}

pub fn locate(move failure: ImportFailure) -> Option<BadRow> {
    let r = bloodfilm.from_source(move failure, split_import).context("loading")
    r.project(row_of)
}
```

`project` visits typed contexts from newest to oldest, then the root. It
skips plain context strings and stops at the first `Some`. A selector
borrows each value and returns an owned result; clone any owned fields you
need. `r.recover(row_of)` consumes the report and returns `Ok(row)` on a
match or `Err(original_report)` on a miss. Assign a replacement to `r.root`
to persist edits. The text-only `Error` path cannot recover application data.

For a source stored directly as a value, return `Report.new(move value)`
as the second part of the split. Give each layer a `Show` implementation
that describes only its own fields. This keeps each cause in the chain
once, even when unrelated causes render identically. Each `wrap` moves
the existing frames into a wider type in linear time. Further wraps nest
`Layer` types; selectors follow the corresponding `Inner` and `Outer`
variants. Projection uses explicit type composition without runtime type
inspection or automatic discovery of source fields.

## Borrow a matching slot

`find_typed` follows the same order as `project` and returns a view of the
first matching slot. For example, wrap a row failure with a `Sheet`, then
add a batch label. The sheet is now inside `Inner` and then `Outer`:

```blood
pub fn sheet_number(r: bloodfilm.Report<bloodfilm.Layer<bloodfilm.Layer<BadRow, Sheet>, str>>) -> Option<u64> {
    let found = r.find_typed { slot =>
        match slot {
            .Inner(item) => item is .Outer,
            .Outer(_) => false,
        }
    }
    if found is .Some(slot) {
        if slot is .Inner(item) {
            if item is .Outer(sheet) { return .Some(sheet.number) }
        }
    }
    .None
}
```

The original row is inside `Inner` and then `Inner`. The view borrows the
report. A miss returns `None`. The search skips text frames and embedded
sources.

To wrap only on failure, use `bloodfilm.with_layer(move result) { "batch 7" }`
when the error is already a report. Success skips the builder. Neither
`with_layer` nor `find_typed` formats the values.

## Retry using the root status

The [retry example](../../examples/bloodfilm/retry_tests.blood) keeps both
HTTP statuses. A gateway's 503 can hide a permanent 403. Only the original
status decides whether to retry. `annotate` adds the operation on failure,
and `find_typed` skips that text to borrow the latest status. Both borrows
remain usable after rendering:

```blood
priv fn check_retry(outer: u64, root: u64, expected: bool) fails { NotFound } {
    let report = bloodfilm.Report.new(status(root)).typed_context(status(outer))
    let failed: Result<u64, bloodfilm.Report<Status>> = .Err(move report)
    let calls: u64 = 0
    let result = bloodfilm.annotate(move failed) {
        calls += 1
        "upload"
    }
    assert calls == 1
    let r = result.err().get()?
    let latest = r.find_typed { _status => true }.get()?
    let original = r.root_cause()
    assert retryable(original) == expected
    check_status(latest, outer, 0)
    check_status(original, root, 0)
    assert r.chain() == ["upload", "$outer", "$root"]
    check_status(latest, outer, 1)
    check_status(original, root, 1)
}
```

Run the complete example from the repository root with Blood 0.0.27.
It installs the checked-out commit into a temporary package and tests
success, 502/429, 503/403 and 403/503.

```sh
(
set -eu
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cp examples/bloodfilm/retry_tests.blood "$work/"
cat > "$work/package.blood" <<EOF
Package {
    name: "retry"
    toolchain: "0.0.27"
    src: "."
    caps: []
    deps: [Dep { name: "bloodfilm", source: .Git { url: "file://$(git rev-parse --path-format=absolute --git-common-dir)", rev: "$(git rev-parse HEAD)", path: "libraries/bloodfilm" }, caps: [] }]
}
EOF
cd "$work"
blood pkg lock
blood test
)
```

## Take ownership of a slot

Use `extract` when a handler needs the original buffer. Its predicate
borrows typed contexts from newest to oldest, then the root. Plain text
contexts are skipped.

```blood
pub fn take_packet(move r: bloodfilm.Report<Vec<u8>>) -> Result<Vec<u8>, bloodfilm.Report<Vec<u8>>> {
    r.extract { bytes => bytes.len() >= 2 && bytes[0] == 7 }
}
```

A hit moves the entire matching slot out and drops the remaining report.
A miss returns `Err` with every slot, note and trace intact. The slot type
must implement `std.Storable`. For a `Layer`, use `match move` on the
returned value to take its payload. `recover` remains useful for computing
a separate result from a borrowed slot.

## Visit sources inside a retained root

Implement `SourceChain` when an application keeps the entire failure in
`root` and wants to inspect the causes it contains. Here a load failure
stores its stages in order from immediate cause to deepest cause.

```blood
@derive(Copy, Show)
pub struct Stage { pub code: u64 }

pub struct Load { pub causes: Vec<Stage> }

impl std.Show for Load {
    fn show(_x: Self, mut s: str) { s.push("load failed") }
}

impl bloodfilm.SourceChain<Stage> for Load {
    fn source_at(root: Self, index: u64) -> Option<view Stage> {
        root.causes.get_view(index)
    }
}

pub fn last_code(r: bloodfilm.Report<Load>) -> Option<u64> {
    let code: Option<u64> = .None
    bloodfilm.Report.visit_sources<Load, Stage>(r) { stage => code = .Some(stage.code) }
    code
}
```

`bloodfilm.Report.chain_with_sources<Load, Stage>(r)` starts with `r.chain()`
and appends the same borrowed sources in order. Equal messages stay distinct.
Only the retained root supplies sources. `source_at` must describe a finite
path starting at index zero, excluding the root, and return `None` at the
end. Use a domain enum for mixed source types. The visitor leaves the root,
attachment depths and trace unchanged.

Choose one route for each wrapper. If `from_source` already moved its
cause into the report, use `chain()` directly. The explicit split records
the wrapper as a context and its cause as the underlying report. Ordinary
rendering never follows additional source fields.

A `Layer` forwards source lookups through `Inner` only. Repeated `wrap`
calls keep the same source indices. For example, given `Load` and `Stage`
above, a sheet context can accompany a retained load failure:

```blood
let r = bloodfilm.Report.new(Load { causes: [Stage { code: 17 }] }).wrap(Sheet { number: 3 })
let lines = bloodfilm.Report.chain_with_sources<bloodfilm.Layer<Load, Sheet>, Stage>(r)
```

The lines contain the sheet, the load and its one stage. If a wrapper
has already been split, its context contributes no further sources.
Only the remaining root can supply additional causes.

## Move a report into an application error type

Use `map_typed` when several operations return the same error type:

```blood
@derive(Show)
pub enum JobError {
    Packet { bytes: Vec<u8> },
    Label { name: str },
}

pub fn packet_failure(move r: bloodfilm.Report<Vec<u8>>) -> bloodfilm.Report<JobError> {
    r.map_typed { move bytes => JobError.Packet(move bytes) }
}
```

The converter consumes the root first, then each typed context from
oldest to newest. It runs once per typed slot and must return a value
without failing. Text frames, notes and the captured trace move unchanged.
Rendering still starts at the outermost context. To inspect embedded
sources after conversion, implement `SourceChain` on the destination type.

## Correct a typed context

Use `visit_mut` to correct the first matching slot without consuming the
report. For example, a ledger import can learn the final sheet number
after a failure:

```blood
pub fn correct_sheet(mut r: bloodfilm.Report<bloodfilm.Layer<BadRow, Sheet>>, number: u64) -> bool {
    r.visit_mut({ item, depth => depth > 0 && (item is .Outer) }) { mut item =>
        item = .Outer(Sheet { number })
    }
}
```

The selector borrows each typed value from the outermost context down
to the root. Depth follows the attachment numbering: the root is zero,
and each context adds one. Plain text contexts count toward depth but
are skipped during selection. The editor receives exclusive access to
the first accepted value, including the whole variant for a `Layer`.
The call returns `true` after that edit. A miss returns `false` without
calling the editor. The frame order, attachment depths and trace stay
intact. Use `project` or `recover` to read the updated value.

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

Blood 0.0.27 has no public stack collector in `std`. Supply one with
`r.capture() { host_trace() }`, returning `Option<str>`. `None` leaves the
report eligible for a later attempt. The first successful capture wins.
`backtrace()` borrows the stored option. `r.capture_if(enabled) { host_trace() }`
skips collection when disabled and always preserves an existing trace.
The caller supplies the policy and collector.

`r.into_boxed()` moves everything into `Box<Report<E>>`.
`bloodfilm.from_boxed(move slot)?` restores the report or fails with
`NotFound` if the caller already took the contents. `r.into_boxed_root()`
exports just `Box<E>`, dropping context, notes and trace. A widened root
keeps its nested `Inner` tags. `bloodfilm.from_boxed_root(move slot)?`
starts a fresh report from that value and fails with `NotFound` for an
empty box. Both conversions keep their concrete types.
