# serotype

Define how a Blood type maps to data once, then choose a format. The package
uses Blood 0.0.27 and needs no host capabilities.

## A record in bytes

```blood
namespace timetable

@derive(serotype.Serialize, serotype.Deserialize)
pub struct Stop {
    @serotype.Serialize(rename: "stopId", alias: "id")
    pub id: u16
    @serotype.Serialize(defaulted)
    pub platforms: Vec<str>
    @serotype.Serialize(omit_none)
    pub note: Option<str>
}

pub fn restore() -> Stop fails { serotype.Error } {
    let origin = Stop { id: 72, platforms: ["North"], note: .None }
    let bytes = serotype.encode(origin)?
    serotype.decode<Stop>(bytes)?
}
```

`to_value` and `from_value<T>` stop at the format-independent `Value` tree.
Maps hold ordered `Entry` pairs, so duplicate keys survive until you choose
a policy. A typed `Map<K, V>` keeps the last value for each key. For untrusted
keys, process the pairs directly or use a collision-resistant collection.

The record derivers accept named, non-linear structs. Each recognized field
may appear once across its wire name and optional input alias. Missing
options become `None`. `defaulted` calls `std.Default` only on absence:
an explicit null still fails for a list. `skip` omits both directions;
`skip_read` supplies the field default and `skip_write` leaves the field
out of the output. `omit_none` suppresses absent options. Unknown fields
are ignored. Use `deny_unknown` for strict input or `extras` to collect the
remaining pairs. `Error.path` locates field and element failures, and binary
syntax errors carry a byte `offset`.
For a pair field named `bounds`, a conversion failure points to `.bounds[0]`
or `.bounds[1]`. An invalid pair shape or length points to `.bounds`.

## JSON request and response bodies

The same `Stop` record can process a UTF-8 body directly. This handler
accepts `{"id":72}` and returns `{"stopId":72,"platforms":["North"]}`.

```blood
pub fn add_platform(body: [u8]) -> Vec<u8> fails { serotype.JsonError } {
    let stop = serotype.decode_json_bytes<Stop>(body)?
    stop.platforms.push("North")
    serotype.encode_json_bytes(stop)?
}
```

For text, use `decode_json<Stop>(text)` and `encode_json(stop)`. To inspect
native values, use `decode_json<serotype.Value>(text)`. Object keys are
unescaped before matching. Every member stays in input order, so both a
repeated name and a name paired with its alias reach the record's duplicate
check. Unknown fields follow the selected decoder's policy. Dynamic objects
retain repeated keys on output too. Check for duplicates before passing
such objects to a system that interprets repeated keys differently.

`JsonError.kind` distinguishes malformed UTF-8 or JSON (`Syntax`), invalid
record data or an unsupported representation (`Data`), numeric range
failures in the JSON model (`Range`), and document limits (`Limit`).
`detail` contains the underlying `Error`, including a byte offset for
syntax failures or a path for field failures. An HTTP handler could use
400 for syntax, 413 for size or depth, and 422 for data or range failures.

Each document allows 1 MiB of input or compact output and 64 nested
containers. Surrounding JSON whitespace is accepted; trailing tokens and
unpaired surrogate escapes fail. Native integers fit `i64` or `u64`.
Fractional and exponent forms use `f64` rounding and remain floating-point data.
Use `Value` to distinguish integer and floating-point input before a typed
conversion. JSON has no separate representation for signed positive
integers. Non-text keys, `Blob`, explicit nested option presence and
nonfinite floats require a custom mapping. The adapter materializes the
tree; the byte limit bounds the document, not total heap use.

Valid integers outside the native range and decimal tokens that overflow
or underflow to zero keep their exact spelling in `Value.Wide`. A permissive
record may ignore them. The parser checks syntax and limits even for ignored
members. Selecting a wide token as a number, or selecting a subtree containing
one as `Value`, reports `Range`. To forward these tokens, decode as `Retained`:

```blood
pub fn forward(body: [u8]) -> Vec<u8> fails { serotype.JsonError } {
    let data = serotype.decode_json_bytes<serotype.Retained>(body)?
    serotype.encode_json_bytes(data)?
}
```

Inspect `data.value` and use `number.text()` on a `.Wide(number)` payload.
Only wide tokens preserve the original number spelling. Ordinary values
use the native cases and compact formatting. The binary codec rejects wide
numbers. Exhaustive matches on `Value` must cover `.Wide`.

### Run an in-memory catalog

The [catalog application](catalog/items.blood) sends two HTTP requests
through `http.App` without opening a socket. `TestReq.body_json` sets the
content type and copies the supplied bytes. The handler passes
`req.body_bytes()` straight to Serotype so escaped duplicates and aliases
reach the schema together.

- `POST /items/check` accepts `id` or `itemId`, emits `itemId`, defaults
  missing `tags` to `[]` and omits an absent `note`. Malformed JSON gets
  400. Unknown fields, duplicate names and `tags: null` get 422.
- `POST /items/review` adds a `reviewed` tag. Open decoding keeps extra
  values in order, including repeated names and the original spelling of
  numbers beyond the range of `u64`.

From `libraries/serotype`, set `STAGE` to a fresh absolute directory outside
any Blood project. The example uses Blood 0.0.27's `http` package and
its standard capability grants. Only the executable writes to stdout.
The workspace owns the toolchain pin and resolves batch paths from its root.

```sh
set -eu
: "${STAGE:?choose a fresh workspace directory}"
mkdir "$STAGE"
mkdir "$STAGE/serotype" "$STAGE/catalog"
cp ./*.blood "$STAGE/serotype/"
sed '/^    toolchain: "0.0.27"$/d; s|"\*|"serotype/*|g' package.blood > "$STAGE/serotype/package.blood"
cp catalog/*.blood "$STAGE/catalog/"
cp catalog/package.lock "$STAGE/"
cat > "$STAGE/workspace.blood" <<'EOF'
Workspace {
    toolchain: "0.0.27"
    members: ["serotype", "catalog"]
    grants: [
        Grant { via: ["http", "schedule"], source: .Blood, caps: [.Clock] }
        Grant { via: ["http", "tls"], source: .Blood, caps: [.Fs] }
        Grant { via: ["http", "tls.io"], source: .Blood, caps: [.Fs, .Net] }
    ]
}
EOF
cd "$STAGE"
blood pkg fetch
export BLOOD_OFFLINE=1
blood check
blood test catalog/items_tests.blood --frozen --read-only-store
blood lint --frozen --read-only-store
blood build catalog.main --frozen --read-only-store -o ./demo
./demo
```

With the locked packages already cached, skip `blood pkg fetch`. The
program prints the status and body of each response:

```text
200 {"itemId":27,"tags":[]}
200 {"itemId":27,"lot":18446744073709551617,"tags":["reviewed"]}
```

## Custom types and variants

```blood
namespace timetable

pub struct Position { pub east: i32, pub north: i32 }

impl serotype.Serialize for Position {
    fn serialize(x: Position) -> serotype.Value fails { serotype.Error } {
        serotype.to_value((x.east, x.north))?
    }
}

impl serotype.Deserialize for Position {
    fn deserialize(v: serotype.Value) -> Position fails { serotype.Error } {
        let (east, north) = serotype.from_value<(i32, i32)>(v)?
        Position { east, north }
    }
}
```

A derived record containing a `Position` uses those methods automatically.
In a handwritten codec, `FieldName` shares one output name and input alias.
Its `or_else` factory runs only on absence. A present null is decoded by
the field type. `write` emits the canonical name and `omit_if` accepts a
predicate that runs before serialization. Both callbacks are noncapturing
function values (`fn() -> T` and `fn(T) -> bool`) without `needs` or `fails`.
Pass them in standalone helpers and call those helpers from your trait methods.

```blood
priv fn default_interval() -> u64 { 7 }
priv fn missing_note(value: Option<str>) -> bool { value.is_none() }

pub fn interval(v: serotype.Value) -> u64 fails { serotype.Error } {
    let key = serotype.FieldName { name: "intervalMinutes", alias: "minutes" }
    serotype.FieldName.or_else<u64>(key, v, default_interval)?
}

pub fn write_note(stop: Stop) -> Option<serotype.Entry> fails { serotype.Error } {
    let key = serotype.FieldName { name: "note" }
    serotype.FieldName.omit_if<Option<str>>(key, stop.note, missing_note)?
}
```

For an extensible record, pass `field_names(keys)` to `extras` on input and
to `flatten(base, rest, reserved)` on output. The latter appends extras in
their original relative order and rejects collisions with declared names
and aliases, even for omitted fields. For a strict record use `deny_unknown`.
`AdjacentCase { tag, content, name, strict }` encodes and checks a named
payload case. Its `strict` flag controls the envelope independently of the
payload decoder. See [contracts_tests.blood](contracts_tests.blood) for
examples of each policy.

For adjacent tags, put the two envelope keys on the enum and give each
variant one positional payload. Use a named record for multiple fields.

```blood
@derive(serotype.Serialize, serotype.Deserialize)
@serotype.Serialize(tag: "action", content: "body")
pub enum Signal {
    @serotype.Serialize(rename: "dim")
    SetBrightness(u16)
    Label(str)
}
```

`Signal.SetBrightness(7)` encodes as `{"action":"dim","body":7}`.
`Label` keeps its declared spelling. A variant rename changes only the
tag value. Payload records use their own field names, aliases and
`omit_none` rules. The envelope requires exactly one tag and one body
in either order. Unknown tags and extra envelope keys fail. Payload
errors start at the content key. The payload decoder controls its own
unknown fields. Use distinct nonempty keys and unique nonempty case
names. See [adjacent_tests.blood](adjacent_tests.blood).

Use `untagged` when the wire carries only the payload:

```blood
@derive(serotype.Serialize, serotype.Deserialize)
@serotype.Serialize(untagged)
pub enum Reading {
    Small(u8)
    Wide(u16)
}
```

Each variant takes one positional payload. Leave the variants and their
arguments unannotated and omit `tag` and `content`. Decoding tries each
payload type against the same value in declaration order. The first
success wins: `7` selects `Small`, `300` selects `Wide`, and `false`
returns `no matching variant` at the enclosing path. A failed trial
discards its error, including a numeric range error.

Encoding writes the payload alone. `Wide(300)` writes `300`. Overlapping
cases can change on a round trip: `Wide(7)` reads back as `Small(7)`.

For fieldless enums, wrap a type deriving `std.Name` and `std.FromName` in
`Named<T>`. For custom layouts, implement the two traits using `tagged` and
`variant_of`. `Tag.External` uses a name or a single-entry map;
`.Internal("kind")` merges a record with its tag and rejects collisions;
`.Adjacent("kind", "data")` keeps the payload separate. Internal decoding
always yields a record, including an empty one for a unit case. Validate
the case name and allowed payload shape in your decoder. `Choice<A, B>`
tries untagged alternatives from left to right. See
[records_tests.blood](records_tests.blood) for a complete event example.

## Adapters and ownership

`Serializer.write_value` and `Deserializer.read_value` are the format
boundary. `write`, `read` and `transcode` handle one tree per call.
`visit` dispatches to `Visitor<T>` with a scalar, `SeqAccess` or `MapAccess`.
Consume every element and pair; `ignore` advances past a pending map value.
The accessors own snapshots of their input and advance only after successful
conversion. A snapshot includes nested values.
See [access_tests.blood](access_tests.blood) for a stateful visitor.

### Reusing decoder state

Implement `Seed<T>` to carry configuration or an existing destination across
calls. `decode_json_seed` validates a complete document and builds one value
tree before invoking the seed. `seeded` takes an existing tree directly.
`visit_elements` and `visit_entries` borrow children in wire order, including
repeated map keys. Convert only the children you need.

```blood
pub struct Samples { pub values: Vec<u8> }

impl serotype.ElementVisitor for Samples {
    fn element(mut s: Samples, index: u64, v: serotype.Value) fails { serotype.Error } {
        if index < 2 { s.values.push(serotype.from_value<u8>(v)?) }
    }
}

impl serotype.Seed<u64> for Samples {
    fn decode_seed(mut s: Samples, v: serotype.Value) -> u64 fails { serotype.Error } {
        serotype.visit_elements(mut s, v)?
        s.values.len()
    }
}

pub fn append(mut s: Samples, body: [u8]) -> u64 fails { serotype.JsonError } {
    serotype.decode_json_seed<u64, Samples>(mut s, body)?
}
```

Traversal stops at the first error. Earlier state changes remain visible.
Errors gain the element index, decoded text key or non-text entry index.
`FieldName.seed` returns `None` on absence and passes an explicit null to
the seed. It checks the canonical name and alias for duplicates first.
`AdjacentCase.seed` checks the envelope before visiting its payload.
See [seed_tests.blood](seed_tests.blood) for strict records, selective
map visits and untagged alternatives. These calls borrow the input only
during decoding; keep owned results in your state.

The included binary format assigns tags 0–10 to null, false, true, signed
integer, unsigned integer, float, text, bytes, sequence, map and explicit
presence. Integers and float bits use eight little-endian bytes. Text and
blobs carry a byte count; sequences and maps carry element and pair counts.
Counts use the same eight-byte encoding. Explicit presence preserves nested
options such as `Some(None)`. `decode` requires one complete item, checks
UTF-8, and permits nesting through depth 64 (root depth zero). A `Decoder`
can read consecutive items; a syntax error leaves its cursor unchanged.
`Decoder.new` copies the input. Use `Decoder.from_vec(move bytes)` to hand
over a buffer directly. Single-item `decode` reads the supplied slice directly.
The built-in `Encoder` appends only complete items. If a write fails,
earlier bytes stay intact and you can write another item. For a custom
`Serializer`, follow its own recovery rules.

`Blob` selects raw bytes; `Vec<u8>` uses sequence semantics. `borrow_blob`
lends a slice tied to an intact encoded blob. General decoding owns its
results and materializes the tree, including unknown fields. Size-limit
untrusted input before decoding. `shared_value` snapshots the contents of
a shared handle; `from_shared_value` creates a fresh handle each time.
Release each one with `std.sync.Shared.release`. Cycles and identity are
outside the wire model.

## Editing JSON records

For a named record, derive `RecordSchema` alongside the two codecs to share
one set of field declarations across strict reads and open edits.

```blood
@derive(serotype.Serialize, serotype.Deserialize, serotype.RecordSchema)
pub struct Item {
    @serotype.Serialize(rename: "itemId", alias: "id")
    pub number: u64
    @serotype.Serialize(omit_none)
    pub note: Option<str>
}

pub fn annotate(body: [u8], text: str) -> str fails { serotype.JsonError } {
    let item = serotype.decode_open_schema<Item>(body)?
    item.fields.note = .Some(text.clone())
    serotype.encode_open(item)?
}
```

`decode_strict<Item>(body)` rejects unknown fields. `decode_open_schema`
retains them in order. Both check decoded names, including aliases, before
typed decoding. `RecordSchema.fields(Option<Item>.None)` lists the policy.
Omission leaves a name reserved. Output-only fields reject input; read-only
fields decode and disappear on output. Fields skipped both ways are unknown.
Conflicting wire names or aliases prevent derivation.

### Selecting one field

`FieldName.seed_json<T, S>(key, mut state, body)` validates the complete
document under the usual limits and scans all top-level names before
invoking the seed. Missing returns `None`; explicit null reaches the seed.
Only the selected subtree becomes a `Value`. The flat document still uses
memory proportional to the input. `FieldName.seed_json_counted` takes an
additional `mut ConversionCount` and resets it per call. `nodes` counts
converted JSON values, including containers; `scalars` excludes containers.
Neither counter includes keys or work done by the parser or seed.

### Handwritten field lists

Declare every typed output name and its optional input alias. The decoder
validates the entire object, resolves aliases and passes only declared
members to the typed decoder under their canonical names.

```blood
@derive(Copy, serotype.Serialize, serotype.Deserialize)
pub struct Ticket { pub id: u64 }

pub fn renumber(body: [u8], id: u64) -> str fails { serotype.JsonError } {
    let key = serotype.FieldName { name: "id", alias: "number" }
    let ticket = serotype.decode_open<Ticket>(body, [move key])?
    ticket.fields.id = id
    serotype.encode_open(ticket)?
}
```

Unknown members keep their order, duplicates and exact value bytes, including
escapes and whitespace within nested values. `raw_extras(ticket)` returns
owned `(decoded key, raw JSON value)` pairs. Keys are decoded and quoted
again. Outer spacing is compact. Typed fields use normal JSON formatting;
omitted fields disappear and newly emitted fields follow the original slots.
Overlapping declarations, repeated known fields and undeclared typed output
are errors. The record owns its retained values. Input and output use the
same size and nesting limits as `decode_json_bytes` and `encode_json`.

### Try a lighting scene

The [lighting package](lighting/scene_tests.blood) reads an adjacent `dim`
command and edits a scene through the public codecs. Save and reopen the
scene between edits to see how `gain` keeps its original spelling. The
scene accepts `brightness` as an alias for `level`. An omitted `zones`
list starts empty; an explicit `null` fails at `.zones`.

From `libraries/serotype`, set `STAGE` to a fresh absolute directory outside
any Blood project. The workspace owns the toolchain pin and resolves batch
patterns from its root, so prefix the staged library's patterns with `serotype/`.

```sh
set -eu
: "${STAGE:?choose a fresh workspace directory}"
mkdir "$STAGE"
mkdir "$STAGE/serotype" "$STAGE/lighting"
cp ./*.blood "$STAGE/serotype/"
sed '/^    toolchain: "0.0.27"$/d; s|"\*|"serotype/*|g' package.blood > "$STAGE/serotype/package.blood"
cp lighting/*.blood "$STAGE/lighting/"
cat > "$STAGE/workspace.blood" <<'EOF'
Workspace {
    toolchain: "0.0.27"
    members: ["serotype", "lighting"]
}
EOF
cd "$STAGE"
export BLOOD_OFFLINE=1
blood test lighting/scene_tests.blood
blood check
blood lint
```

## Signed object keys

Use `serotype.decode_json<serotype.SignedMap<str>>(text)` for an object
such as `{"-2":"a","7":"b"}`. Access `result.entries.lookup(-2)` and
pass `result` to `serotype.encode_json`. Keys must be unique canonical
decimal `i64` strings. Leading zeros, plus signs and negative zero are
invalid. Use `Map<str, str>` when `"07"` is a label. The wrapper uses
text keys in the value model; use plain `Map<i64, str>` for binary integers.

## License

MIT. See [LICENSE](LICENSE).
