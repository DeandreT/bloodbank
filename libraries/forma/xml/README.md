# forma.xml

Read and write UTF-8 XML in Blood 0.0.27. `forma.xml` uses the official `xml`
scanner. It needs no host services. The application decides how to obtain and
deliver bytes.

Use `libraries/forma/xml` as the Git dependency path for `forma.xml`.
The event reader and writer work independently of the tree package.

## Pull events

```blood
namespace example

pub fn count_points(input: str) -> u64 fails { forma.xml.Error } {
    let r = forma.xml.Reader.from_str(input)?
    let count: u64 = 0
    loop {
        match r.next()? {
            .Item { event } => {
                if (event.kind == forma.xml.Kind.Start || event.kind == forma.xml.Kind.Empty) &&
                    event.name.uri == "urn:map" && event.name.local == "point" {
                    count += 1
                }
            }
            .Eof => return count
            .NeedMore => fail forma.xml.Error { at: r.offset(), fault: .Incomplete }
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

## Forward one element's inner XML

Call `forward_inner` immediately after pulling a `Start`. It consumes the
matching end tag, including when descendants have the same name. The sink
receives only the bytes between the two tags. For
`<r><p>a&amp;<p/>b<![CDATA[c]]></p><z/></r>`, select the first `p` to
receive `a&amp;<p/>b<![CDATA[c]]>`. The next pull returns `<z/>`.

This sink accepts up to 4 KiB at a time. The caller can drain and reuse it
when it fills, even in the middle of a UTF-8 scalar.

```blood
namespace example

pub struct Page {
    pub data: std.bytes.Bytes = std.bytes.Bytes.new()
}

impl forma.xml.ByteSink for Page {
    fn write_some(mut sink: Self, bytes: [u8]) -> u64 fails { forma.xml.WriteError } {
        if sink.data.len() >= 4096 { return 0 }
        let n = std.num.min(bytes.len, 4096 - sink.data.len())
        sink.data.push_bytes(bytes[0..n])
        n
    }
}

pub fn resume(mut reader: forma.xml.Reader, mut page: Page) -> forma.xml.ForwardStep fails {
    forma.xml.Error, forma.xml.ForwardError
} {
    reader.forward_inner(mut page)?
}
```

- `NeedMore`: push more input or mark physical EOF with `finish`, then resume.
- `Blocked`: the sink returned zero. Deliver `page.data.view_of()` to its
  destination and clear the page once consumed, then resume. Positive short
  writes automatically continue with the unwritten suffix.
- `Done { start, end }`: the half-open source range of the inner bytes.
  Deliver any remaining page data. `reader.offset()` now follows the closing
  tag. An expanded empty element has a zero-length range. A plain `Empty`
  event has no separate end tag and needs no forwarding.

`write_some` may fail with `WriteError { code }` when it accepted **zero**
bytes in that call. Report any accepted prefix as a positive count first.
`ForwardError` carries that code, the cumulative `accepted` count and `at`,
the next undelivered source offset. Retry `forward_inner` to resume there.
`forwarded()` reports acknowledged bytes even if parsing subsequently fails.
While paused, `next()` returns `InvalidEvent` and leaves the transfer intact.
The parser may have consumed a pending token beyond the acknowledged bytes.
Reporting more bytes than offered closes the reader.

Forwarding preserves whitespace even with trimming enabled. It uses the
reader's existing validation and limits, retaining at most one additional
raw event across writes. It never indexes or reparses the subtree. Earlier
output stays delivered if a later XML error occurs.

### Forward decoded text

Call `reader.forward_text(mut page)?` immediately after `Start` to receive
descendant text, decoded references and CDATA in order. For example,
`<p>A&amp;<b>雪</b><![CDATA[<]]></p>` yields `A&雪<`. Comments, processing
instructions and tags produce no bytes. Lexical references keep their
spelling when unresolved. Trimming stays off during transfer.

Use the same progress loop and resume with the same method and sink.
A pause can split a UTF-8 character. `forwarded()` counts output bytes;
`Done` still gives the inner source range. On sink failure `at` points to
the next source byte in literal content or the opening `&` for a decoded
reference. Parsing errors retain their source positions. The reader keeps
one pending value, subject to token and replacement limits, plus its
usual input buffer and namespace stack.

### Change an existing attribute

For a `Start` or `Empty` event, use `writer.write_attribute(event, "u",
"id", "A&B")?` in place of `writer.write(event)?`. In
`<x xmlns:p='u'  p:id='7' id="9" a="&#65;"/>` only `p:id='7'` changes,
to `p:id='A&amp;B'`. An empty URI selects unqualified attributes.

Pass an unmodified event and the same surrounding namespace context.
The writer checks the original tag in a separate reader using its current
limits and reference budget, then validates the edited bytes normally.
Only the emitted tag spends the writer's budget. Custom dictionaries use
numeric escapes for inserted special characters. Missing targets,
namespace declarations and invalid replacements fail before output.
The original event remains available for exact replay with `write`.

## Resolve QName values and custom references

Use `next_scoped()` for an owned snapshot on a `Start`, `Empty` or `End`
event. `reader.resolve` still sees only open scopes. A retained snapshot
includes the closing element's declarations, including synthetic ends.

```blood
namespace example

pub fn measure() -> str fails { forma.xml.Error } {
    let refs = forma.xml.References.new(64)
    refs.define("unit", "kg")?
    let r = forma.xml.Reader.with_references(refs)
    r.push("<x xmlns:p='urn:mass' type='p:Weight' label='&unit;'/>")?
    r.finish()
    let .Item { event } = r.next_scoped()? else {
        fail forma.xml.Error { at: 0, fault: .InvalidEvent }
    }
    let .Some(scope) = event.scope else {
        fail forma.xml.Error { at: event.start, fault: .InvalidEvent }
    }
    let name = scope.resolve_qname(event.attributes[1].value)?
    return "${name.uri} ${name.local} ${event.attributes[2].value}"
}
```

This returns `urn:mass Weight kg`. A bare QName value uses the default
namespace; pass `false` as the second argument to suppress it. Attribute
names keep their usual namespace rules. QName errors index the decoded
value. Each pull allows 128 effective bindings and 16 KiB of prefix and URI
bytes by default. Pass a byte limit up to 64 KiB to `next_scoped`. A limit
failure closes the reader. Ordinary `next()` skips snapshots.

`References` holds up to 128 unique XML names, 1,024 bytes per key and
64 KiB total for keys and values. Each reader and writer copies the table
and independently charges custom output bytes across the stream (1 MiB
by default, 64 bytes above). A nonempty table forces split references
and rejects unknown names at `&`, even in lexical mode. Custom names take
precedence over predefined names. Numeric references retain their XML
meaning. Replacements are literal and never rescanned. Only ordinary
attributes and text use the table. Namespace declarations, CDATA and DTD
policy are unchanged. No external resources are loaded.

When a custom table overrides a predefined name, `text`, `quoted_text`
and ordinary `Field` values use a numeric escape for that name. For example,
if `amp` means `and`, `text("A&B")` emits `A&#38;B` and reads back as `A&B`.
An explicit `reference("&amp;")` still emits `&amp;` and reads back as `and`.
Namespace declarations keep standard XML escaping.

For byte-exact replay, leave `trim_start` and `trim_end` off when reading.
Use `Writer.with_references(refs, opts)` with the same table and compatible
limits and policies, including `fragment` or `allow_doctype` when needed.
Call `write(event)` for every event through EOF, then finish the writer.
The writer cannot recover whitespace already trimmed by the reader.
`reference(raw)` checks one spelling immediately. Pending text may exceed
the expansion budget at the next markup or at `finish`. Use `Writer.new()`
to generate standard XML from decoded values. Document indexing uses the
standard reader.

## Inspect an inert document type

```blood
namespace example

pub fn inspect() -> str fails { forma.xml.Error } {
    let opts = forma.xml.Options { allow_doctype: true, lexical_references: true }
    let s = "<!DOCTYPE r [<!ENTITY sky 'blue'>]><r>&sky;</r>"
    let doc = forma.xml.deserialize(s, opts)?
    let .Some(first) = doc.event(0) else {
        fail forma.xml.Error { at: 0, fault: .InvalidEvent }
    }
    return first.raw
}
```

`allow_doctype` permits one `Doctype` before the root. The example returns
`<!DOCTYPE r [<!ENTITY sky 'blue'>]>`. The event stores the declared root
spelling in `name.qualified` and the text from that name through the byte
before the closing `>` in `value`. The scanner carries quoted literals,
comments, processing instructions and bracket depth across pushes. The
entire declaration must fit the token and unread-buffer limits. `forma.xml`
checks the envelope and subset boundaries. It does not validate a DTD,
compare its declared name to the root, open external identifiers, or
interpret parameter entities or replacement text.

`lexical_references` is independent. It forces split reference events in
text and preserves an unknown XML name as `GeneralRef`. For `&sky;`,
`name.qualified` is `sky`, and `raw`, `value` and `doc.text(doc.root())`
retain `&sky;`. Numeric references must still be legal. Attribute values
use strict resolution unless a custom table supplies a name. Namespace
bindings always use strict resolution. Pass the same options
to `Writer.new` to replay events. `serialize` uses the document's options.

`Options { fragment: true }` lets a `Reader` or `Writer` process empty input,
top-level text, CDATA and sibling elements such as `<a/><b/>`. Each element
must balance and namespace scopes close normally. XML declarations and
document types are forbidden in fragments. `deserialize` and `decode`
require a document and reject this option.

### Line endings

Choose `event.normalized(.Xml10)` for CRLF and CR to LF, or
`event.normalized(.Xml11)` to also map CR followed by NEL, standalone NEL
and U+2028 to LF. Use the declaration's version or the version required by
your application. Text and `attribute.normalized(version)` normalize literal
line endings before reference decoding, so `&#13;` stays a carriage return.
CDATA, comments and instruction bodies keep entity spellings literal.
These accessors leave source offsets, `raw` and `value` untouched.

## Generate XML

```blood
namespace example

pub fn message(title: str) -> str fails { forma.xml.Error } {
    let w = forma.xml.Writer.new()
    w.start("note", [forma.xml.Field { name: "lang", value: "en" }])?
    w.text(title)?
    w.empty("break")?
    w.cdata("a < b")?
    w.end("note")?
    forma.xml.Writer.finish(move w)?
}
```

`message("A & B")` produces
`<note lang="en">A &amp; B<break/><![CDATA[a < b]]></note>`.
Supply plain values to `text` and `Field`. `text` leaves both quote marks
literal. Use `quoted_text` to emit `&quot;` and `&apos;` in character data
while keeping tabs and line feeds literal. Both methods escape an input
ampersand, even when it starts a reference spelling.
`reference` takes one complete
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

pub fn title() -> str fails { forma.xml.Error } {
    let doc = forma.xml.deserialize("<title>A &amp; <b>B</b></title>")?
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
control references are outside this profile. Document types and unknown
references fail by default. No external entity is loaded.

`Error` carries a `fault` and zero-based byte offset `at`. A mismatched end
points to its `<` and leaves the open element on the stack. The reader's
`offset()` can already be past that tag. An invalid reference points to `&`.
After `finish`, `Unclosed` means the scanner reached EOF with elements still
open; `Incomplete` reports truncated input. Only `Eof` signals success.
Track the bytes from successful pushes separately from the reader cursor.
A failing `next` closes the reader. A buffer capacity failure on `push`
leaves input untouched; drain available events or retry with a smaller chunk.

Defaults: 1 MiB per token, 4 MiB unread input, 128 attributes per tag,
128 open elements, 1,024 bytes each per name and namespace URI. Configure
these with `Options`. A zero buffer limit selects twice the token limit.
`deserialize` also caps events plus attributes at 65,536 and stored resolved
URI bytes at 16 MiB. Use the incremental API for larger documents and drain
the writer periodically to bound accumulated output.

MIT licensed. See [LICENSE](LICENSE).
