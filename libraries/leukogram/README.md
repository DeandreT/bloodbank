# Leukogram

Leukogram merges test selections and checks unordered results against the
selected names. It uses Blood 0.0.27 and the standard library, with no host
capabilities.

## Combine two selections

Run `blood test` in this package. The example is the first test in
`selectors_tests.blood`.

```blood
namespace leukogram

test "combine checks and read results in selection order" {
    let plan = merge(["tide", "wind"], ["wind", "rain"])?
    assert plan.names == ["tide", "wind", "rain"]
    assert plan.overlap == ["wind"]
    let report = reconcile(plan.names, [
        Outcome { name: "rain", status: .Pass },
        Outcome { name: "wind", status: .Pass },
        Outcome { name: "tide", status: .Pass },
    ])?
    assert report.complete() && report.all_passed()
    assert report.passed == plan.names
}
```

`merge(left, right)` keeps the left list and appends new names in right
order. `Selection.overlap` lists shared names in **left** order. Each input
must be unique. `Duplicate` identifies the `side` (`.Left`, `.Right` or
`.Expected`) and the zero-based `first` and `repeated` indices. The earliest
repeat wins within a list. The left list is checked first.

## Read a report

`reconcile(expected, actual)` rejects duplicate expectations. Each `Outcome`
has a `name` and a `Status` (`.Pass`, `.Fail` or `.Skip`).

- `passed`, `failed`, `skipped` and `missing` follow expectation order.
  Count passes with `report.passed.len()`.
- `duplicates` and `unexpected` each list distinct names in ascending string
  order. A repeated unknown name appears in both. Only a single observation
  of an expected name earns status credit. Two passes for one name leave
  that name in `duplicates`, even if another name is missing.
- `complete()` requires exactly one result per expected name and no extras.
  A failure or skip still covers its test. `all_passed()` also requires at
  least one pass and no failures or skips. Two empty lists give complete
  coverage and `all_passed() == false`.

Names are exact strings, including empty strings, whitespace and Unicode.
Leukogram never interprets patterns, trims names or normalizes text. It
sorts indices and compares whole names. Inputs stay unchanged; outputs own
their strings. Allow linear space for indices and slots plus the output
bytes. Callers set any limits on input counts and name lengths.
