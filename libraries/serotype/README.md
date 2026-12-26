# serotype

Define how a Blood type maps to data once, then choose a format. The package
uses Blood 0.0.23 and needs no host capabilities.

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
For a custom default, call `lookup` and handle `.None` in a handwritten
decoder. `required` and `defaulted` take a field name and one alias; pass
`""` for no alias.

For fieldless enums, wrap a type deriving `std.Name` and `std.FromName` in
`Named<T>`. For payloads, implement the two traits using `tagged` and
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
Discard the encoder if a write fails.

`Blob` selects raw bytes; `Vec<u8>` uses sequence semantics. `borrow_blob`
lends a slice tied to an intact encoded blob. General decoding owns its
results and materializes the tree, including unknown fields. Size-limit
untrusted input before decoding. `shared_value` snapshots the contents of
a shared handle; `from_shared_value` creates a fresh handle each time.
Release each one with `std.sync.Shared.release`. Cycles and identity are
outside the wire model.

## License

MIT. See [LICENSE](LICENSE).
