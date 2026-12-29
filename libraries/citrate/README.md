# Citrate

Citrate reads, edits and writes UTF-8 JSON in Blood 0.0.26. It uses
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

## Checked raw payloads

```blood
@derive(std.Json)
pub struct Notice {
    pub payload: citrate.RawValue,
}

pub fn wrap(input: [u8]) -> str fails { citrate.Error } {
    let value = citrate.RawValue.new(input)?
    citrate.raw_field("payload", value, .Pretty)
}
```

`RawValue.new` validates UTF-8, escapes and exactly one value. It removes
outer JSON whitespace and owns the original interior, including repeated
members and number spellings. `get()` lends that text. `encode` writes a
checked field unquoted in a derived record. Use `raw_field` or
`write_raw_field(mut sink, key, bytes, layout)` to indent an envelope
while keeping its payload untouched. `write_raw(mut sink, bytes)` emits
just the validated value. Both writers reject invalid bytes before the
first sink call. For example, `1 2` fails with `Error`; a destination
failure returns `WriteError` with the accepted prefix.

Use `RawValue` when constructing records from untrusted input. The
standard `@std.Json(raw: true)` string field has an infallible encoder
that can substitute `null` for invalid input. A generic writer cannot
recover the original string after this substitution. Generic `pretty`
reformats embedded values. Typed decoding, including `RawValue` fields,
uses the standard depth limit.

## Externally tagged variants

```blood
pub fn location(bytes: [u8]) -> (u64, str) fails { citrate.Error } {
    let v = citrate.variant(bytes)?
    citrate.as_pair<u64, str>(v, "Point")?
}
```

`newtype("Count", 8u64)?.render(.Compact)` emits `{"Count":8}`.
`pair_variant("Point", 8u64, "east")?.render(.Compact)` emits
`{"Point":[8,"east"]}`. Call `variant` on text or bytes, dispatch on
`.name`, and use `as_newtype<T>`, `as_pair<A, B>` or
`as_tuple(v, name, arity)` for the declared shape. `tuple_variant`
takes a slice of checked values. `as_tuple` returns checked items.
These helpers require exactly one member. Typed decoders see the original
payload, so alias collisions and repeated known fields remain detectable.
Payload errors use positions relative to that payload. `as_pair` includes
the array prefix and any whitespace preceding the failed item.
Use the declared variant name to distinguish an array-valued newtype
from a tuple. Unit variants can use ordinary JSON strings.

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

Use `to_value_with(record, .Sorted)` at conversion and
`object_with(fields, .Sorted)` after map edits. Both sort recursively.
`encode_ordered(tree, .Sorted, .Pretty)` also applies the policy at
output. `.Insertion` keeps current slots. An ordinary map stores no
sorting policy, so pass it explicitly each time. `object_by_keys(fields,
keys)` accepts a complete permutation for this object only; unknown,
repeated or missing keys fail. These conversions use the owned-tree
depth limit and resolve duplicate keys. Perform strict typed checks first.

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

### Insert through an object path

```blood
pub fn readings() -> str fails { NotFound } {
    let tree: std.json.Value = .Null
    let _ = citrate.insert(mut tree, "/a/b", std.json.Value.from_u64(1))?
    let _ = citrate.insert(mut tree, "/a/c", std.json.Value.from_u64(2))?
    let _ = citrate.insert(mut tree, "/a/b", std.json.Value.from_u64(3))?
    citrate.encode(tree)
}
```

This returns `{"a":{"b":3,"c":2}}`. `insert` appends missing keys and
keeps an existing key in its slot. A new key returns `.None`; replacing
an explicit null returns `.Some(.Null)`. An empty path replaces the root.
The operation builds missing objects and turns a null parent into an
object, so `/0` on null creates a key named `0`. Traversal through an
existing array requires an in-range canonical index. Arrays never grow.
The edit uses a cloned tree and commits it only on success. Malformed
paths, missing array indices and traversal through other scalars fail
with `NotFound` and leave the original tree unchanged.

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

### Emit an array one item at a time

```blood
pub fn send<S: citrate.Sink>(mut sink: S) -> u64 fails { citrate.WriteError } {
    let seq = citrate.Sequence.begin(mut sink)?
    seq.push(mut sink, 1u64)?
    seq.push(mut sink, "雪")?
    seq.push(mut sink, 3u64)?
    seq.finish(mut sink)?
}
```

Use the same sink for each call. `begin` writes `[`, `push` emits a
compact item and any preceding comma, and `finish` consumes the writer
and emits `]`. An empty sequence writes `[]`. For a lazy producer, use
`write_sequence<T, S>(mut sink, next)` with `next: () -> Option<T>`.
The writer requests the first item after the opening bracket succeeds
and requests each subsequent item after the previous bytes are accepted.
It buffers one encoded item at a time. Individual item size is uncapped.

The example emits `[1,"雪",3]`. A failure after four accepted bytes
leaves `[1,"` and reports `WriteError.written == 4`. The lazy producer
has supplied just two items. A failure after five bytes leaves only the
first byte of `雪` at the end. Counts include punctuation and measure
bytes, so the prefix can be invalid UTF-8. Discard incomplete output.
Further pushes and `finish` repeat a failed push's error without writing.

## Pull readers and incremental formatting

```blood
pub fn next_sample<S: citrate.Source>(mut reader: citrate.Reader, mut source: S)
    -> Option<Sample> fails { citrate.Error, citrate.ReadError } {
    citrate.read_next<Sample, S>(mut reader, mut source)?
}

pub fn indent<S: citrate.Sink>(mut sink: S, bytes: [u8])
    -> u64 fails { citrate.Error, citrate.WriteError } {
    citrate.format_to(mut sink, bytes, citrate.Format {
        indent: "\t", max_output: 65536,
    })?
}
```

Construct `Reader.new(max_value_bytes, max_depth)` and keep the same
reader and source for the sequence. Implement `Source.read` by filling
up to the destination length, returning zero only at EOF. Report a failed
read separately from any delivered bytes. The reader retains up to 4096
bytes of read-ahead plus the in-flight frame. `offset()` counts consumed
input, excluding unread bytes. `ReadError.consumed` includes whitespace
and any partial frame before a failed read. `next_raw(mut source)` permits
the configured depth; `read_next` additionally applies typed limits.
EOF and calls following a failure yield `.None`.

### Read a sequence of externally tagged values

`read_tagged` pulls one frame and calls a converter for either a JSON
string (`.Unit`) or a single-member object (`.Payload`). For example,
`"Pause" {"Level":3}` yields two different commands:

```blood
@derive(Copy)
pub enum Control { Pause, Level(u64) }

pub fn control(tag: citrate.Tagged) -> Control fails { citrate.Error } {
    match tag {
        .Unit(name) => {
            if name == "Pause" { return .Pause }
            fail citrate.Error {
                kind: .Data, offset: 0, line: 1, column: 1,
                message: "unexpected control name",
            }
        },
        .Payload(v) => .Level(citrate.as_newtype<u64>(v, "Level")?),
    }
}

pub fn next_control<S: citrate.Source>(mut reader: citrate.Reader, mut source: S)
    -> Option<Control> fails { citrate.ReadError, citrate.TaggedError } {
    citrate.read_tagged<Control, S>(mut reader, mut source) { tag => try control(tag) }?
}
```

`v.payload` retains the original checked JSON, including repeated keys
and interior whitespace. `{"Pause":null}` is a payload object. The
converter returns an owned result; clone the payload to keep it. No list
of earlier frames is retained. Use one `Reader` throughout the sequence.

`TaggedError.index` counts complete preceding frames from zero, including
any read with `next_raw` or `read_next`. `path` is an escaped JSON Pointer
to the payload, or the empty root pointer for a unit or envelope failure.
`detail` carries stream-wide byte offset, line and byte column. Return
converter errors relative to the payload or unit string. A bad tuple
arity points at the opening bracket. Source failures use `ReadError`.
Any failure exhausts the reader, including when it has read ahead.
The configured framing budget and the standard 128-level typed limit
both apply to externally tagged objects.

`format_to` first validates a complete byte slice, then writes tokens
and indentation incrementally. It preserves key order, repeats and
scalar spellings. `Format.indent` accepts spaces and tabs, including an
empty string. The byte budget defaults to `std.u64.MAX`. Exceeding it
stops at the exact byte limit, which can split a UTF-8 sequence.
`WriteError.written` counts all bytes accepted across fragments.
Discard incomplete output. The formatter retains the validation document;
it does not allocate the expanded output. See `contracts_tests.blood` for
short reads, injected failures and example record adapters.

`Error` carries a zero-based byte offset, one-based line and byte column,
message, optional field and category (`.Syntax`, `.Eof`, `.Data` or
`.Limit`). Invalid UTF-8 and isolated UTF-16 surrogates fail. Discard
a stream after an error; subsequent feeds repeat it.

## Pull items from one array

```blood
pub fn next_id<S: citrate.Source>(mut items: citrate.ArrayReader, mut input: S)
    -> Option<u64> fails { citrate.Error, citrate.ReadError } {
    citrate.ArrayReader.next<u64, S>(mut items, mut input)?
}
```

Start with `citrate.ArrayReader.new(1024, 16)` and reuse the same source.
Each item can occupy 1024 wire bytes and 16 nested containers, excluding
outer punctuation and surrounding whitespace. Typed decoding also enforces
its usual 128-level ceiling. Reads retain up to 4096 bytes of input plus
storage for one element and its decoding. By default a pull consumes the
following comma or closing bracket before returning an item. Continue to `.None`
to check trailing whitespace and EOF. Previously delivered items stand.
On failure `index()` counts delivered items; `offset()` counts consumed
bytes excluding read-ahead. JSON errors carry absolute positions and
source errors report `consumed`. Further pulls return `.None`.

Use `ArrayReader.before_separator` when a string, array or object should
reach the caller as soon as it decodes. The next pull checks the comma or
closing bracket. Keep pulling through `.None` to check the whole input.
A later error leaves earlier items delivered. Numbers and literals still
wait for their separator. The source may still fill the same input buffer.

From `libraries/citrate`, run `blood test --engine native -k "split snow"`
to see how both modes handle `["雪" 2]` and `["雪",` one byte at a time.
The missing comma leaves only the early reader with a committed string.
After a comma, both readers have committed the string before they report EOF.

```blood
pub fn names<S: citrate.Source>(mut input: S) -> str fails { citrate.Error, citrate.ReadError } {
    let reader = citrate.ArrayReader.before_separator(1024, 16)
    let text = ""
    while citrate.ArrayReader.next<str, S>(mut reader, mut input)? is .Some(name) {
        text.push(name)
    }
    move text
}
```

## Replace a raw subtree

```blood
pub fn change(doc: std.json.Doc) -> std.json.Doc from {} fails { NotFound, citrate.Error } {
    let value = citrate.RawValue.new("1.2300e+02")?
    citrate.replace_raw(doc, "/samples/0", value, 256)?
}
```

`replace_raw` preserves every other byte of `doc.raw()` (which excludes
outer whitespace) and returns an independent flat document. An empty
pointer replaces the root. Missing paths and invalid indices fail with
`NotFound`; repeated decoded matches at any selected key fail with `.Data`.
Unrelated repetitions remain intact. The depth limit applies to the entire
result. The edit buffers and validates that result before returning it;
it leaves the original untouched and never constructs a recursive value.

MIT licensed.
