# Bloodwood

Bloodwood reads UTF-8 XML into an immutable tree. It needs Blood 0.0.23 and
the official `xml` package. The library takes a string and uses no host
capabilities. Run `blood pkg lock` to resolve dependencies, then `blood test`.

## Read a document

```blood
test "read a shipment" {
    let d = bloodwood.parse("<box xmlns='urn:store' xmlns:m='urn:measure'><item m:kg='4' label=''>Tea <b>leaf</b> mix</item></box>")?
    let root = d.root_element()
    assert root.named("urn:store", "box")
    for item in d.descendants(root.id) {
        if !item.named("urn:store", "item") { continue }
        assert item.attribute("urn:measure", "kg") is .Some(v) && v == "4"
        assert item.attribute("", "label") is .Some(v) && v.is_empty()
        assert item.attribute("", "missing").is_none()
        assert d.text(item.id) is .Some(v) && v == "Tea "
        assert d.text_content(item.id) == "Tea leaf mix"
    }
}
```

`parse` and `parse_with` own a copy of the input. `input()`, `root()`,
`root_element()`, `node(id)` and `descendants(id)` lend views. Keep the
document alive while using them. Clone a value to keep it independently.
IDs are zero-based preorder indices **local to one document**. Another
document may reuse an index for a different node. `node` returns `.None`
outside the current tree. Index zero is the synthetic root, whose children
include comments and processing instructions outside the document element.

`children(id)` lists direct children in order. `ancestors(id)` starts at
the node and ends at the synthetic root. `descendants(id)` includes the
node and lends a contiguous slice. `elements(id, uri, local)` returns the
matching IDs in that slice. Each node exposes `parent`, `previous`, `next`,
`first` and `last`. `walk(id, .NextSibling)` follows a link repeatedly,
starting at `id`; other axes are `.PreviousSibling`, `.FirstChild` and
`.LastChild`. Use `first_element_child`, `last_element_child`,
`parent_element`, `previous_element` and `next_element` for element links.

`text` reads a text or comment node, or an element's first child when it
is text. `tail` reads the immediately following text sibling for any node.
`element_tail` does so only for an element. `text_content`
joins all descendant text in order. CDATA and adjacent character data
coalesce. A `.Pi` node stores its target in `name.local` and data in `value`
(empty when absent). `pi_data()` distinguishes an absent payload from
an empty payload after a whitespace separator. Leading separator whitespace
is skipped; trailing whitespace after data remains. The XML declaration
produces no node.

```blood
test "inspect processing instructions and surrounding text" {
    let d = bloodwood.parse("<r><?hint?>a<?hint ?>b<x/>c</r>")?
    let nodes = d.descendants(0)
    assert nodes[2].pi_data().is_none()
    assert nodes[4].pi_data() is .Some(v) && v.is_empty()
    assert d.element_tail(2).is_none()
    assert d.tail(2) is .Some(v) && v == "a"
    assert d.element_tail(6) is .Some(v) && v == "c"
}
```

## Namespaces and duplicate fields

Use `named_local(local)` and `elements_local(id, local)` to match elements
across namespaces. Supply the case-sensitive local part without a prefix.
The search includes the starting element and returns matching IDs in
document order. An unknown ID gives an empty result. Use `named(uri, local)`
and `elements(id, uri, local)` when the namespace matters.

`attribute_local(local)` returns the first matching value in source order
across all namespaces. `attribute_node_local(local)` lends that attribute,
including its name and spans. Both take a case-sensitive local name without
a prefix and skip namespace declarations. An empty first value is present.
Use `attribute(uri, local)` or `attribute_node(uri, local)` to select a
specific namespace when several fields share a local name.

```blood
test "read the first code and track a default namespace reset" {
    let d = bloodwood.parse("<r xmlns='u' xmlns:p='v' p:code='7' code='9'><a xmlns=''><b/></a><c/></r>")?
    let r = d.root_element()
    assert r.attribute_local("code") is .Some(v) && v == "7"
    assert r.attribute("", "code") is .Some(v) && v == "9"
    assert d.namespace_binding(3, "") is .Some(v) && v.is_empty()
    assert d.namespace_uri(3, "").is_none()
    assert d.namespace_binding(4, "") is .Some(v) && v == "u"
    assert d.namespace_binding(4, "missing").is_none()
}
```

```blood
test "collect labels across namespaces" {
    let d = bloodwood.parse("<r xmlns='urn:shop' xmlns:m='urn:meta'><label/><m:label/><label xmlns=''/></r>")?
    assert d.root_element().named_local("r")
    assert d.elements_local(0, "label") == [2, 3, 4]
    assert d.elements(0, "", "label") == [4]
}
```

```blood
test "the same local name can have two meanings" {
    let d = bloodwood.parse("<r xmlns:a='urn:left' xmlns:b='urn:right' a:id='1' b:id='2'><a:x xmlns:a='urn:inner'/><a:x/></r>")?
    assert d.root_element().attributes.len() == 2
    assert d.elements(0, "urn:inner", "x") == [2]
    assert d.elements(0, "urn:left", "x") == [3]
    let bad = "<r xmlns:a='urn:left' xmlns:b='urn:left' a:id='1' b:id='2'/>"
    let result = try bloodwood.parse(bad)
    assert result is .Err(e) && e.fault is .DuplicateAttribute
}
```

An empty URI selects an unqualified name. The default namespace applies
to elements only. `namespace_uri(id, "")` reads the effective default;
`xmlns=''` clears it. `namespace_binding(id, prefix)` keeps the nearest
binding, including an inherited reset as `.Some("")`. Missing bindings
and unknown IDs return `.None`. Both lookups recognize the implicit `xml`
prefix. `prefix(id, uri)` finds a nonempty prefix.
`namespaces(id)` lists effective explicit bindings, nearest first.
`xml` resolves implicitly to `bloodwood.XML_URI`. Each element keeps its
own `declarations` separately from its ordered `attributes`.

## Locations and limits

```blood
test "locate a mismatched close" {
    let result = try bloodwood.parse_with("<r>\n<x></r>", bloodwood.Options { max_depth: 8 })
    assert result is .Err(e) && e.fault is .MismatchedClose
    if result is .Err(e) {
        assert e.position.row == 2
        assert e.position.column == 4
    }
}
```

`Error` carries a `fault`, `span` and `position`. Spans use half-open
byte offsets into `input()`. `attribute_node` provides the whole attribute,
name and unquoted value spans. `position(offset)` counts rows and Unicode
scalar columns from one, treats CRLF as one line break, clamps to EOF and
rounds down inside a scalar. `raw_position(offset)` counts only LF as a
line break and counts CR as one column. For example, byte 5 in
`"<r>a\rb</r>"` is row 1, column 6 in raw coordinates and row 2, column 1
in XML coordinates. Use `bloodwood.raw_position(source, e.span.start)` for
raw coordinates when parsing fails. Markup expanded from an entity points into its
declaration. `Unclosed` covers the innermost open element through the end of
the input fragment when the scanner reaches EOF. For a truncated token it
marks the scanner's error offset with a zero-width span.

A merged text span covers its contributing source ranges, including any
CDATA delimiters. Use `text_origin` to locate individual decoded bytes.

`Options` defaults to 32 MiB input, 500,000 nodes including the synthetic
root, 512 element levels, 512 attributes per tag including namespace
declarations, and 16 MiB of resolved URI copies. At most 100,000 references
may appear across content and attributes. Lower these bounds for small
messages. The parser accepts XML 1.0 with an optional UTF-8 declaration.

DTD processing defaults to disabled, including empty document types.
`Options { allow_dtd: true }` accepts a matching document type with
internal general entities, comments and simple `ELEMENT` declarations
(`EMPTY`, `ANY` or `(#PCDATA)`). The parser checks declaration syntax
without enforcing a content model. Entity and declared element names use ASCII letters,
digits, `_`, `-` and `.`, starting with a letter or `_`. The defaults
allow 256 combined entity and element declarations and 4 MiB of cumulative replacement bytes, charged
at every expansion; nesting stops at 16. Replacement markup must balance
within the entity. Internal references are checked on use.

## Supply literal text for a SYSTEM identifier

```blood
test "resolve a label from memory" {
    let source = "<!DOCTYPE r [<!ENTITY label SYSTEM 'urn:label'>]><r>&label;</r>"
    let catalog: Vec<bloodwood.EntityText> = [bloodwood.EntityText { system_id: "urn:label", text: "Tea & fruit" }]
    let opts = bloodwood.Options { allow_dtd: true, max_nodes: 3 }
    let d = bloodwood.parse_with_entities(source, opts, catalog)?
    assert d.text_content(1) == "Tea & fruit"
}
```

Only `parse_with_entities` with DTD processing enabled and a nonempty
catalog accepts `SYSTEM` general entities. Each identifier must match one
entry exactly at declaration time, even for unused entities. Duplicate or
empty identifiers and illegal XML characters fail. Values are literal text
with XML line endings normalized. Markup and references in a value stay
literal. Source spans point to the reference. Attribute use is rejected.

The parser checks the catalog before copying it. Its entry count is
independently capped by `max_entities`. Input, identifiers and values share
`max_bytes`. Each use consumes a reference and charges the original UTF-8
value length against the expansion budget. Node and nesting limits still
apply. The library performs no external I/O. External subsets, `PUBLIC`
identifiers, parameter entities, other DTD declaration kinds and schema
validation remain unsupported.

See `tree_tests.blood` and `parse_tests.blood` for additional examples.

## Locate a field and inspect nearby nodes

```blood
test "read a label as written" {
    let d = bloodwood.parse("<r xmlns:p='urn:card'><a/><b p:id='A&amp;B'><i/></b><c/></r>")?
    let offset = d.input().find("amp;")?
    assert d.attribute_at(3, offset) is .Some(a) && a.value == "A&B"
    if d.attribute_at(3, offset) is .Some(a) {
        assert d.source_text(a.value_span) is .Some(raw) && raw == "A&amp;B"
    }
    assert d.namespace_declaration(3, "p") is .Some(site) && site.owner == 1
    assert d.preceding(3, 2) == [2]
    assert d.following(3, 2) == [5]
}
```

`attribute_at(id, offset)` searches ordinary attributes on that element by
byte offset, from the first name byte through the closing quote. Offsets
inside a multibyte character count as hits. `declaration_at` searches only
namespace declarations on that element. `namespace_declaration(id, prefix)`
walks outward to the nearest written declaration, including a default reset.
Use `""` for the default. The implicit `xml` binding has no source site.
A site carries the declaring element ID, the whole field span, the qualified
name span and the unquoted value span. All spans are half-open.

`source_text(span)` lends the original bytes as text. Empty ranges at valid
character boundaries succeed. Reversed, out-of-bounds and split-scalar
ranges return `.None`. Keep spans with their document. An entity expanded
twice can give two nodes the same source range.

`preceding(id, limit)` and `following(id, limit)` return up to `limit`
nearest node IDs on that side, both in document order. They exclude the
starting node, its ancestors and its descendants. Text, comments and
processing instructions count; attributes and declarations are separate.
Unknown IDs yield empty results or `.None`. Preceding can scan the earlier
nodes; following starts directly after the subtree. Neither allocates a
result larger than the number of available matches.

## Trace decoded text

```blood
test "find a reference in mixed content" {
    let d = bloodwood.parse_with_origins("<r>A&amp;<![CDATA[雪]]>B</r>", bloodwood.Options {}, [], 4)?
    assert d.text(2) is .Some(t) && t == "A&雪B"
    if d.text_origin(2, 1) is .Some(hit) {
        assert d.source_text(hit.span) is .Some(raw) && raw == "&amp;"
    }
}
```

Pass a text node ID and a zero-based byte offset within its decoded value.
Every byte in a scalar points to the same half-open source span. This covers
the whole reference, a literal scalar inside or outside CDATA, or both bytes
of a normalized CRLF. For internal entities `span` points into the declaration
and `invocation` names the outermost use in document content. Catalog text
has no source bytes in the document, so `span` identifies its reference.
Missing IDs, other node kinds, end offsets and unindexed documents give `.None`.

The final argument caps records across the document. Each nonempty literal
segment between references, CDATA boundaries and CRLF pairs takes one record.
Each CRLF pair, character reference or nonempty catalog replacement takes one
more. Exceeding the cap fails with `.Limit`; zero permits no text records.
The other entry points build no index.

## Borrow the input

```blood
test "inspect a retained input" {
    let source = "<r a='x'>plain<b/>a&amp;b</r>".clone()
    let d = bloodwood.parse_view(source)?
    assert d.text(1) is .Some(v) && v == "plain"
    assert d.tail(3) is .Some(v) && v == "a&b"
}
```

`parse_view` uses default parsing options. Keep the caller's string alive
and unchanged through the last use of `DocumentView`. `input()` and checked
`source_text(span)` borrow it directly. `text`, `tail` and `attribute` lend
the source slice when its bytes equal the value, otherwise the decoded value.
The view owns its nodes and their decoded strings. The scanner uses temporary
input storage. Use `parse` for a document that can outlive the input.
