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
is text. `tail` reads the immediately following text sibling. `text_content`
joins all descendant text in order. CDATA and adjacent character data
coalesce. A `.Pi` node stores its target in `name.local` and data in `value`
(empty when absent). The XML declaration produces no node.

## Namespaces and duplicate fields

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
rounds down inside a scalar. Markup expanded from an entity points into its
declaration. A merged text span covers its contributing source ranges.

`Options` defaults to 32 MiB input, 500,000 nodes including the synthetic
root, 512 element levels, 512 attributes per tag including namespace
declarations, and 16 MiB of resolved URI copies. At most 100,000 references
may appear across content and attributes. Lower these bounds for small
messages. The parser accepts XML 1.0 with an optional UTF-8 declaration.

DTD processing defaults to disabled, including empty document types.
`Options { allow_dtd: true }` accepts a matching document type with
internal general entities and comments. Entity names use ASCII letters,
digits, `_`, `-` and `.`, starting with a letter or `_`. The defaults
allow 256 declarations and 4 MiB of cumulative replacement bytes, charged
at every expansion; nesting stops at 16. Replacement markup must balance
within the entity. References are checked on use. External identifiers,
parameter entities, other DTD declaration kinds and schema validation are
outside this interface. No resolver performs external I/O.

See `tree_tests.blood` and `parse_tests.blood` for additional examples.
