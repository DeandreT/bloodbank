# Ligature

Read and write UTF-8 XML in Blood 0.0.23. Ligature uses the official `xml`
scanner. It needs no host services. The application decides how to obtain and
deliver bytes.

## Pull events

```blood
namespace example

pub fn count_points(input: str) -> u64 fails { ligature.Error } {
    let r = ligature.Reader.from_str(input)?
    let count: u64 = 0
    loop {
        match r.next()? {
            .Item { event } => {
                if (event.kind == ligature.Kind.Start || event.kind == ligature.Kind.Empty) &&
                    event.name.uri == "urn:map" && event.name.local == "point" {
                    count += 1
                }
            }
            .Eof => return count
            .NeedMore => fail ligature.Error { at: r.offset(), fault: .Incomplete }
        }
    }
}
```

For a stream, construct `Reader.new()`. Push a byte slice, then call `next()`
until `NeedMore`. Chunks can end inside a UTF-8 scalar, tag, attribute,
reference or delimiter. Call `finish()` once at physical EOF and keep pulling
through `Eof` to validate the entire document. `from_str` pushes one complete
buffer and calls `finish` for you. Events own their strings, so later pushes
can compact the scanner buffer safely.

- `start..end` is the half-open byte range in the original input. `raw` retains
  the spelling, including quotes, delimiters and whitespace. `value` holds
  decoded character data, comment or CDATA content, or the bytes between an
  instruction's target and `?>`. A leading UTF-8 BOM has its own event.
- `Empty` identifies `<point/>`. With `Options { expand_empty: true }` the
  `Start` carries the original token and the synthetic `End` has zero length.
  Save `depth()` before a start to skip its subtree with `skip_to_depth`.
  A `false` result asks for another chunk and the same saved depth.
- A `Name` contains `qualified`, `prefix`, `local` and `uri`. An empty URI
  means no namespace. `attribute("p:id")` looks up an exact spelling;
  `attribute_ns("urn:map", "id")` accepts any equivalent prefix. The default
  namespace applies to elements only. `resolve(prefix)` sees currently open
  elements; use the event's resolved names after closing a scope.
- Predefined and numeric references produce individual `Reference` events.
  `split_references: false` combines them with adjacent text. Whitespace and
  line endings are preserved. `trim_start` and `trim_end` independently trim
  XML spaces from each text event, which can change mixed content.

## Generate XML

```blood
namespace example

pub fn message(title: str) -> str fails { ligature.Error } {
    let w = ligature.Writer.new()
    w.start("note", [ligature.Field { name: "lang", value: "en" }])?
    w.text(title)?
    w.empty("break")?
    w.cdata("a < b")?
    w.end("note")?
    ligature.Writer.finish(move w)?
}
```

`message("A & B")` produces
`<note lang="en">A &amp; B<break/><![CDATA[a < b]]></note>`.
Supply plain values to `text` and `Field`. `reference` takes one complete
spelling such as `&#x21;`. `cdata` splits embedded `]]>` safely. Other methods
include `bom`, `declaration`, `comment`, `instruction` and `indent(levels)`.
`escape`, `escape_attribute` and `unescape` also work on standalone strings.

`write(event)` replays `event.raw` exactly; changes to decoded fields do not
change that spelling. Use the construction methods to write edited values.
`drain()` returns output so far and keeps the validation state. The writer
can only validate pending text and document completeness once following
markup or `finish` arrives. Discard partial output on failure when atomicity
matters. `finish` consumes the writer and returns the remaining bytes as text.

## Documents and data binding

```blood
namespace example

pub fn title() -> str fails { ligature.Error } {
    let doc = ligature.deserialize("<title>A &amp; <b>B</b></title>")?
    doc.text(doc.root())?
}
```

This returns `A & B`. `inner_xml` returns `A &amp; <b>B</b>`. `children`
lists direct element indices in order; `event(index)` returns an owned
snapshot. Indices belong to one document. `serialize(doc)` replays its events,
including the prolog and epilog. Default settings preserve the original bytes.
For application types, implement `Codec.to_element` and `Codec.from_element`
and use `encode(value)` and `decode<T>(input)`. See
[the label example](codec_tests.blood) for shape validation and field mapping.

## Validation and bounds

The reader checks a single root, literal start/end pairing, comment syntax,
namespace bindings and duplicate expanded attribute names. XML declarations
accept `1.0` and `1.1` with optional UTF-8 encoding and `standalone` in that
order. Both use the scanner's XML 1.0 character repertoire. XML 1.1 restricted
controls and line-ending normalization are outside this profile. DTDs and
unknown references fail. No external entity is loaded.

`Error` carries a `fault` and zero-based byte offset `at`. A mismatched end
points to its `<`, an invalid reference to `&`, and an unclosed element to
EOF. A failing `next` closes the reader. A buffer capacity failure on `push`
leaves input untouched; drain available events or retry with a smaller chunk.

Defaults: 1 MiB per token, 4 MiB unread input, 128 attributes per tag,
128 open elements, 1,024 bytes each per name and namespace URI. Configure
these with `Options`. A zero buffer limit selects twice the token limit.
`deserialize` also caps events plus attributes at 65,536 and stored resolved
URI bytes at 16 MiB. Use the incremental API for larger documents and drain
the writer periodically to bound accumulated output.

MIT licensed. See [LICENSE](LICENSE).
