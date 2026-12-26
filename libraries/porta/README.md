# porta

Work with absolute URLs in Blood 0.0.23. The library uses `std.url` and has no
external dependencies. Parsing, editing, serialization and path conversion
require no host services.

## Add a direct dependency

Blood 0.0.23 checks every function in a downloaded package, even if you only
call `porta.parse`. Because `Url.socket_addrs` needs `std.sys.Dns`, include
`.Net` in your package's `caps` and in the `Dep` entry for `porta`:

```blood
Package {
    name: "catalog"
    toolchain: "0.0.23"
    caps: [.Net]
    deps: [
        Dep {
            name: "porta"
            source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "18ea1a46f94702c5d33b9d1a18c681278c72ab75", path: "libraries/porta" }
            caps: [.Net]
        }
    ]
}
```

Choose a commit that contains the APIs you use. Run `blood pkg lock` in your
application directory. This direct dependency needs no separate `Grant`.
If `porta` is transitive, the root must also approve `.Net` with a `Grant`
whose `via` lists the dependency path to `porta`.

The declaration allows network access. Parsing and editing never perform DNS
lookups. For offline address resolution, call `socket_addrs` inside
`provide { std.sys.Dns.Memory }` and supply records with `std.sys.DnsTable.set`.
If your package must forbid `.Net` entirely, it cannot use this external
dependency under Blood 0.0.23.

## Resolve a reference and edit its query

```blood
let base = porta.parse("https://LAB.example:443/archive/2025/index")?
let page = base.join("../2026/./index#notes")?
page.append_pair("topic", "soil + water")?
assert page.as_str() == "https://lab.example/archive/2026/index?topic=soil+%2B+water#notes"
assert page.origin() == "https://lab.example"
assert page.slice(.BeforePath, .AfterQuery)? == "/archive/2026/index?topic=soil+%2B+water"
```

`parse` and `parse_bytes` produce an owned `Url`. A malformed input raises
`std.Malformed { at }`. The WHATWG parser normalizes special schemes, default
ports, addresses and dot segments. `join` resolves any valid reference,
including one that changes the authority. Check the result with `same_origin`
when the destination matters. Opaque origins serialize as `"null"` and always
return false from `same_origin`. `make_relative` returns a reference only when
resolving it from the base reproduces the target; it may return `.None`.

## Diagnose input and edits

```blood
let parsed = porta.parse_detailed("https://lab.example/a%zz")?
assert parsed.warnings.len() == 1
let page = parsed.url.join_detailed("report?section=%2B")?
assert page.warnings.is_empty()
let u = page.url.clone()
let notices = u.set_detailed(.Path, "/archive/%")?
assert notices.len() == 1
assert (try u.set_detailed(.Port, "70000")).is_err()
assert u.path() == "/archive/%"
```

`parse_detailed` and `join_detailed` return the canonical URL plus ordered
`InvalidPercent` warnings for the supplied text. Offsets count UTF-8 bytes
from zero. `warnings(text)` also works independently. It scans the original
input before normalization. A malformed escape in a special host can still
make the whole URL invalid.

`ParseError` distinguishes a missing base, an opaque base, and invalid ports
or hosts in explicit `//` authorities. Port offsets identify a bad digit or
overflow; host offsets identify the start of the host. This classification
uses the authority spelling after a parse failure. Unusual slash forms and
other unclassified failures use `Malformed` with the parser's offset.
`set_detailed` accepts `.Host`, `.Port`, `.Path`, `.Query` and `.Fragment`.
It returns warnings for the new component and leaves the URL unchanged on
failure. A port is decimal `0` through `65535`; an empty string clears it.

## Inspect and save

```blood
let u = porta.parse("https://[2001:db8::8]:8443/a%2Fb?#")?
assert u.host_str() == "[2001:db8::8]"
if u.host() is .Some(.Ipv6(address)) {
    assert address.text() == "2001:db8::8"
}
assert u.query() == .Some("")
assert u.fragment() == .Some("")
let snapshot = u.parts()
assert porta.from_parts(snapshot)? == u
let text = std.json.encode(u)
assert std.json.decode<porta.Url>(text)? == u
```

- `as_str`, `scheme`, `username`, `password`, `host_str`, `path`, `authority`
  and `slice` borrow from the URL. `into_string` consumes it. `position` gives
  UTF-8 byte offsets for the `Before…` and `After…` boundaries of scheme,
  username, password, host, port, path, query and fragment. A missing field has
  zero width. A reversed slice fails with `Error.ReversedRange`.
- `host()` distinguishes domain text and binary IPv4/IPv6 addresses. An empty
  host returns `.None`; `has_authority()` also recognizes `file:///` and empty
  authorities. `port()` gives the explicit non-default value, including zero.
  `port_or_known_default()` fills in known defaults. `socket_addrs` needs
  `std.sys.Dns` and accepts an optional fallback for unknown schemes.
- `parts()` copies the canonical encoded `std.url.Url` fields.
  `from_parts()` reparses the text and rejects inconsistent fields.
  JSON stores a single canonical string. **These representations and
  `authority()` can contain passwords.** Keep them out of logs.
- For original spelling, `parse_view` borrows the input under the RFC 3986
  slice grammar. Use its `text` for exact round trips: individual slices can
  lose an empty port delimiter or supply `/` for a missing path. It rejects raw
  spaces and accepts some authorities that a special scheme would reject.

### Typed fields

```blood
let u = porta.parse("https://catalog.example/")?
u.push_segment("a/b")?
u.set_pairs(porta.parse_form("k=+&k=%2B"))?
let field = u.to_field(.Binary)
assert porta.from_field(field)? == u
assert u.as_str() == "https://catalog.example/a%2Fb?k=+&k=%2B"
```

`to_field(.Readable)` returns `Field.Text` with the canonical string.
`to_field(.Binary)` returns `Field.Utf8` with exactly its UTF-8 bytes.
The enclosing codec supplies any field tags and lengths. `from_field`
validates absolute URLs and canonicalizes either representation. Derived
`std.Json` records can use a `porta.Url` field directly.

## Build paths and forms

```blood
let u = porta.parse("https://lab.example/files/")?
u.pop_if_empty()?
u.push_segment("east/1%")?
assert u.path() == "/files/east%2F1%25"
let pairs = porta.parse_form("tag=a+b&tag=%2B&flag")
assert pairs[0].value == "a b"
assert pairs[1].value == "+"
u.set_pairs(pairs)?
assert u.query() == .Some("tag=a+b&tag=%2B&flag=")
```

`set_path` accepts a path with existing escapes. `push_segment` treats `%` and
`/` as data and skips `.` and `..`. Use `pop_segment` to remove one segment.
Opaque URLs have no segment list. `set_username`, `set_password`, `set_host`,
`set_ip_host`, `set_port`, `set_scheme`, `set_query` and `set_fragment`
reparse edits before replacing the original. Invalid edits raise `porta.Error`.
Pass `.None` to remove optional fields; an empty query or fragment keeps its
delimiter. Empty passwords normalize away.

Use `parse_form_bytes` for a raw form body and `parse_form` for UTF-8 text.
Pass the body without a leading `?`. Both return ordered, owned key-value
pairs. They split on literal `&`, skip empty fields, and split each remaining
field at its first literal `=`. A missing value becomes the empty string.
Repeated keys and empty names are preserved.

The installation example above pins an earlier revision. To use
`parse_form_bytes`, choose a commit that includes it and refresh your lock.

```blood
let body: Vec<u8> = ['q', '=', '%', 'C', '3', 0xA9, '&', 'q', '=', '+', '%', '2', 'B']
let fields = porta.parse_form_bytes(body)
assert fields[0].value == "é"
assert fields[1].value == " +"
```

Within each name and value, a literal `+` becomes a space and each `%HH`
contributes one byte. The parser decodes UTF-8 after combining escaped and
literal bytes. Malformed escapes stay literal and invalid UTF-8 becomes `�`.
Neither parser raises a decoding error. Keep the original bytes if you need
exact input spelling. `serialize_form` always emits `key=value`.
`append_pairs` preserves existing query spelling.
For individual UTF-8 components, `encode`, `decode` and `decode_lossy` treat
plus literally. `decode` rejects malformed escapes and invalid UTF-8.

## Files and limits

```blood
let dir = porta.from_directory_path("/data/field notes")?
let file = dir.join("day-1.txt")?
assert file.to_file_path()? == "/data/field notes/day-1.txt"
```

`from_file_path` and `from_directory_path` take absolute UTF-8 POSIX paths.
`from_windows_path` and `to_windows_path` handle drive-absolute and UNC text.
Conversions are lexical: URL parsing normalizes dot segments and drive syntax.
Paths exclude query and fragment. POSIX output rejects remote authorities.
`from_file_bytes` and `to_file_bytes` preserve non-UTF-8 POSIX filenames.
For example, a single byte `0xFF` becomes `%FF`, while the three literal
characters `%FF` become `%25FF`. Both POSIX decoders reject malformed
escapes, encoded slashes and NUL bytes. Only `to_file_path` also requires
UTF-8. Device paths and filesystem access checks are outside this API.

## Multilingual hosts

```blood
let u = porta.parse("https://bücher.example/catalog")?
assert u.host_str() == "xn--bcher-kva.example"
u.set_host(.Some("क्%E2%80%8Dष.example"))?
assert u.host_str() == "xn--11b2ezcw70k.example"
```

For special schemes, `parse`, `parse_bytes`, `parse_host`, `join` and host
replacement check the same mapped Unicode labels, including labels supplied
as `xn--` text. An invalid replacement leaves the URL unchanged. A virama
can precede either joiner. A zero-width non-joiner can also separate joining
letters in the contexts defined by RFC 5892. An RTL domain activates the
RFC 5893 direction rules for all its nonempty labels.

Blood 0.0.23 supplies Unicode 18.0 nontransitional UTS #46 mapping, NFC and
A-label validation. Direction, joining type and virama checks use Unicode
17.0.0 properties and defaults. Characters first assigned later may have
different properties. This policy does not apply ContextO checks, strict
DNS length limits or strict hyphen checks. `unicode_host` uses stricter
display defaults and can fail. Opaque hosts and the borrowed syntax view
skip contextual domain validation.

Run the local suite with `blood test`. DNS examples in the tests use an
in-memory resolver.

Code is MIT licensed. `properties.blood` contains derived Unicode Character
Database ranges for `Bidi_Class`, `Joining_Type` and
`Canonical_Combining_Class` under [Unicode-3.0](LICENSE-UNICODE).
