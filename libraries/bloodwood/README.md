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
and `elements(id, uri, local)` when the namespace matters. Attribute queries
always match both the URI and local name.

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
`xmlns=''` clears it. `prefix(id, uri)` finds a nonempty prefix.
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
declaration. A merged text span covers its contributing source ranges.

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
