# porta

Work with absolute URLs in Blood 0.0.23. The library uses `std.url` and has no
external dependencies. Parsing, editing, serialization and path conversion
require no host services.

## Add a direct dependency

Blood 0.0.23 checks every function in a downloaded package, even if you only
call `porta.parse`. Because `Url.socket_addrs` needs `std.sys.Dns`, include
`.Net` in your package's `caps` and in the `Dep` entry for `porta`. Replace
the placeholders with the repository URL and a reviewed commit:

```blood
Package {
    name: "catalog"
    toolchain: "0.0.23"
    caps: [.Net]
    deps: [
        Dep {
            name: "porta"
            source: .Git { url: "<repository URL>", rev: "<commit>" }
            caps: [.Net]
        }
    ]
}
```

This direct dependency requires no other capabilities or `Grant` entries.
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

`parse_form` takes the body without `?`. It keeps repeated fields in order,
skips empty fields, splits on the first `=` and decodes `+` as space.
Malformed escapes remain literal; invalid UTF-8 becomes `�`. `serialize_form`
always emits `key=value`. `append_pairs` preserves existing query spelling.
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
Output rejects encoded separators, NULs and malformed UTF-8. Device paths,
non-UTF-8 filenames and filesystem access checks are outside this API.

`unicode_host` uses the standard library's domain decoder. Non-ASCII special
hosts use nontransitional UTS #46 mapping and NFC. Blood 0.0.23 omits Bidi and
ContextJ/O checks and can accept unchecked ASCII `xn--` labels during parsing.
Display decoding can fail. Parsing supplies no recoverable syntax-warning
callback. Form and segment operations return owned collections.

Run the local suite with `blood test`. DNS examples in the tests use an
in-memory resolver.

MIT licensed.
