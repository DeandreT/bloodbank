# Citrate

Citrate reads, edits and writes UTF-8 JSON in Blood 0.0.23. It uses
`std.Json` for typed records and `std.json.Value` for owned trees. All
entry points are in `citrate`. The package has no external dependencies
and requests no host capabilities.

## Records

```blood
@derive(std.Json)
pub struct Sample {
    pub probe: str,
    pub count: u64,
}

pub fn bump(bytes: [u8]) -> str fails { citrate.Error } {
    let sample = citrate.decode_bytes<Sample>(bytes)?
    if sample.count < std.u64.MAX { sample.count += 1 }
    citrate.pretty(sample)
}
```

`decode<T>(text)` and `decode_bytes<T>(bytes)` validate exactly one
document before applying the type's decoder. `encode` returns compact
text, `encode_bytes` returns a byte vector, and `pretty` indents by two
spaces. The standard pretty formatter falls back to compact output when
it exceeds its formatting budget. `to_value(record)` and
`from_value<Sample>(tree)` cross the typed boundary through JSON text.
Derived records follow the standard field and duplicate policies.

## Objects and pointers

```blood
pub fn mark(text: str) -> str fails { citrate.Error, NotFound } {
    let tree = citrate.parse(text)?
    let previous = citrate.replace(mut tree, "/queue/0", .Null)?
    let fields = citrate.as_map(tree)?
    fields.insert("previous", move previous)
    citrate.encode(citrate.object(fields))
}
```

For `{"queue":["cedar"],"id":7}` this returns
`{"queue":[null],"id":7,"previous":"cedar"}`. `parse` and `parse_bytes`
keep the first position of each decoded key and the last value assigned
to it, recursively. `parse_with(bytes, .Sorted)` sorts keys at every
level. `as_map` makes an editable `Map<str, std.json.Value>`; use
`shift_remove` when deletion should retain order. Reserve this unseeded
map for trusted keys. Parsing groups keys by sorting indices.

`value.get_view("id")` and `value.at_view(0)` borrow a child. An absent
child gives `.None`; an explicit null gives `.Some` with `is_null()`
true. `pointer(tree, "/a~1b/~0")` returns an owned copy under `a/b` then
`~`. An empty pointer addresses the root. Missing paths, bad escapes
and noncanonical array indices fail with `NotFound`. `replace` returns
the old subtree and leaves the original untouched on lookup failure.
Both operations clone the tree once. `select` walks a document by
reference and reparses only the selected span into an independent
`std.json.Doc`. Use `.raw()` for its original bytes or `.root()` for
typed access. A missing or malformed path fails with `NotFound`; strict
validation of the selected span can fail with `citrate.Error`.

Numbers keep their original spelling, including integers of arbitrary
length, negative zero and exponents. Use `as_u64`, `as_i64`, `as_f64`,
`as_bool` or `as_str` for optional conversions. Finite floats use the
standard shortest round-trip encoding. Nonfinite floats encode as null.

## Raw and deep inputs

```blood
@derive(std.Json)
pub struct Packet {
    @std.Json(raw: true)
    pub payload: str,
}

pub fn extract(bytes: [u8]) -> str fails { citrate.Error, NotFound, std.Malformed } {
    let doc = citrate.document(bytes, 1024)?
    let selected = citrate.select(doc.root(), "/payload")?
    std.text.from_utf8_slice(selected.raw())?
}
```

`raw(text)` returns one validated value with only outer JSON whitespace
removed. A raw field in a record preserves internal whitespace, escapes
and duplicate keys through compact encoding. Pretty output reformats
the entire document. `document` borrows its input and uses a flat arena
with an explicit depth budget. Keep the input alive while reading it.
`select` copies the selected bytes into its own document buffer, so
the selection can outlive both the original document and its input.
Pass the input byte count as the budget for all representable
nesting in that input. `raw` does this automatically. Owned parsing,
typed decoding and streams use the standard 128-level limit.

## Chunked input and short writes

```blood
pub fn count_values(bytes: [u8]) -> u64 fails { citrate.Error } {
    let stream = citrate.Stream.new(65536)
    let count: u64 = 0
    let at: u64 = 0
    while at < bytes.len {
        let step = stream.feed(bytes[at..bytes.len], true)?
        at += step.consumed
        if step.value.is_some() { count += 1 }
    }
    count
}
```

Pass `false` for nonfinal chunks. Reuse the stream and feed every
unconsumed suffix. A delimiter can finish a buffered number with zero
bytes consumed. At EOF pass `true` with the last suffix or an empty
slice to flush a pending scalar. `offset()` reports consumed bytes.
Only the current value needs buffering. The byte limit excludes outer
whitespace. `parse_many(bytes, limit)` collects all results. Containers
and quoted strings delimit themselves; follow a number or literal with
whitespace, a self-delimiting value or EOF.

`write(mut sink, value, .Compact)` and `.Pretty` serialize one whole
value before calling `Sink.write`. The sink returns the number accepted
or fails with `WriteError { written, message }` for that call. Citrate
retries short writes, rejects zero progress and returns the cumulative
byte count on success or failure. A failed sink may contain a prefix.
See `stream_tests.blood` for a bounded sink.

`Error` carries a zero-based byte offset, one-based line and byte column,
message, optional field and category (`.Syntax`, `.Eof`, `.Data` or
`.Limit`). Invalid UTF-8 and isolated UTF-16 surrogates fail. Discard
a stream after an error; subsequent feeds repeat it.

MIT licensed.
