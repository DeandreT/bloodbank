# Hilum

Hilum parses command lines in Blood 0.0.27. Pass `parse` and `update` the
words **after** the executable name. Pass `parse_multicall` the complete
argument vector, including the executable name. Parsing returns a value or
raises `cli.Usage`. The caller decides what to print and when to exit.

## Add Hilum from Git

In `package.blood`, allow `.Env` in your app's `caps` and grant it to
Hilum in `Dep.caps`:

```blood
Package {
    name: "app"
    toolchain: "0.0.27"
    src: "."
    caps: [.Env]
    deps: [
        Dep {
            name: "hilum"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "5e14f092a29e875f19bd83a6797b3dd69f4d5422"
                path: "libraries/hilum"
            }
            caps: [.Env]
        }
    ]
}
```

Run `blood pkg lock`, then `blood check`. Locking and fetching can succeed
without `.Env`, but the compiler checks Hilum's exported `parse_env`
functions even if you only call `c.parse(words)?`. That call uses the words
you supply and needs no `std.sys.Env` provider at runtime.

## Declare a command

```blood
namespace app

pub fn sheet_width(words: Vec<str>) -> u16 fails { cli.Usage } {
    let c = hilum.Command.new(cli.Header {
        name: "grid-sheet", about: "Lay out a survey sheet", version: "1.2",
    })
    let draw = c.sub(cli.ROOT_CMD, "draw", ["d"], "Draw one sheet")
    c.arg(draw, hilum.Arg {
        id: "width", short: "w", aliases: ["columns"], value_name: "CELLS",
        parser: .Unsigned { low: 1, high: 800 }, env: "SHEET_WIDTH",
        fallback: .Some("80"), help: "Cells across the sheet",
    })
    c.arg(draw, hilum.Arg { id: "draft", action: .SetTrue })
    c.arg(draw, hilum.Arg { id: "final", action: .SetTrue })
    c.group(draw, hilum.Group { members: ["draft", "final"], required: true })
    let m = c.parse_with(words, [cli.EnvVal { name: "SHEET_WIDTH", value: "120" }])?
    m.read<u16>(draw, "width")?
}

test "width comes from the most specific source" {
    assert sheet_width(["d", "--draft"])? == 120
    assert sheet_width(["draw", "--final", "-w96"])? == 96
}
```

`parse_with` prefers an explicit value, then the first matching environment
entry, then `fallback`. Empty strings count as values. `parse` uses an empty
environment. For a live process, `c.parse_env(std.os.args())?` needs
`std.sys.Env`; an application can provide it with `provide { std.sys.Host }`.
The command stays reusable across parses.

Use `cli.ROOT_CMD` for root fields. Each `sub` returns a handle for that
command tree. Parent options also work after the child name. A command with
children requires one unless you call `optional_sub(parent)`; the returned
handle can hold fields for the unnamed action. `m.child(parent)` yields the
selected named child, if any.

### Control scope and selection

The default field scope is `.Global`. An option with `scope: .Local` must
appear in its declaring command, before entering a child. Read a global value
with its declaring handle even when it appeared after the child name.

```blood
namespace app

pub fn sketch(words: Vec<str>) -> hilum.Matches fails { cli.Usage } {
    let c = hilum.Command.new(cli.Header { name: "sketch" })
    c.arg(cli.ROOT_CMD, hilum.Arg { id: "paper", scope: .Local })
    c.arg(cli.ROOT_CMD, hilum.Arg { id: "trace", action: .SetTrue, scope: .Global })
    let draw = c.sub(cli.ROOT_CMD, "draw", [], "Draw the selected layers")
    c.children(cli.ROOT_CMD, .Optional, hilum.ChildOptions { infer: true })
    c.arg(draw, hilum.Arg {
        id: "layers", range: .Some(hilum.CountRange { max: 3 }), parser: .NonEmpty,
    })
    c.arg(draw, hilum.Arg { id: "mode", parser: .Choices { names: ["view", "export"] } })
    let writing = hilum.When { id: "mode", equals: .Some("export") }
    c.arg(draw, hilum.Arg { id: "path", required_if: [writing.clone()] })
    c.arg(draw, hilum.Arg {
        id: "format", fallback: .Some("screen"),
        defaults: [hilum.DefaultRule { condition: writing, value: "sheet" }],
    })
    c.parse(words)?
}

test "a short command name and a global switch" {
    let m = sketch(["--paper=A4", "dr", "--layers", "sky", "lake", "--trace"])?
    assert m.present(cli.ROOT_CMD, "trace")
}
```

Call `children(parent, policy, options)` once per parent. Choose `.Required`
or `.Optional`. `hilum.ChildOptions {}` defaults both fields to `false`.
Set `infer: true` to accept a unique prefix of a canonical name. Exact names
and aliases win. With `external: true`, the first unknown child word and all following
tokens become `m.external`. Read `parent` and `name` for the selected command.
`byte_tail` holds every following word as an owned `std.bytes.Bytes`, including
empty words, option spellings and literal `--`. `tail` holds the same words
as strings when all are UTF-8. Otherwise `tail` is empty; use `byte_tail`
for the complete sequence. Reserve the child slot for names in this mode; avoid
mixing it with parent operands. Hilum never executes an external command.

`range` takes inclusive word counts from 1 to 255. It consumes up to the
maximum per occurrence, before delimiter splitting. Further words follow
normal operand rules. A missing optional field is allowed. Use `required`
to demand an occurrence. For a named range leave `arity` at 1 and omit
`default_missing`. Use `.Append` for several batches. For a final positional,
the range applies to its total word count. `allow_hyphens` lets a named
range take negative values. A long option or `--` ends that range.

Set `terminator: ";"` on a named range to end one occurrence with a
standalone `;`. For example, `["--args", "a", "b", ";", "--verbose", "out"]`
gives `args` two values and leaves `--verbose` and `out` for normal parsing.
The marker is optional and consumes no value slot, even immediately after
the maximum. Stopping before the minimum raises `MissingValue`. An attached
`--args=;` or embedded `a;b` is data. Each occurrence starts afresh.
Choose a word without a leading dash; the empty string disables termination.
Outside that range the word has its ordinary meaning.

`required_if` matches any listed condition. `defaults` uses the first match
before `fallback`. Conditions inspect explicit and environment values after
normalization, independent of declaration order. Omit `equals` to check
presence. Defaults never activate a condition. For two alternatives, set
`overrides: ["other"]` on either field: the last command-line occurrence
wins in either order, even over a malformed environment value. Between two
environment values the later declaration wins. Use `last_wins` to allow
repeating one scalar. `source` and `values` describe winners; `indices` and
`occurrences` describe original input, including overridden arguments.

### Repeated options and utility children

```blood
namespace app

test "retain each pair and let info run without input" {
    let c = hilum.Command.new(cli.Header { name: "bundle" })
    c.arg(cli.ROOT_CMD, hilum.Arg { id: "input", required: true })
    c.arg(cli.ROOT_CMD, hilum.Arg {
        id: "pair", action: .Append, delimiter: ",",
        range: .Some(hilum.CountRange { max: 3 }),
    })
    let info = c.sub(cli.ROOT_CMD, "info", [], "Inspect a record")
    c.arg(info, hilum.Arg { id: "id", required: true })
    c.children(cli.ROOT_CMD, .Optional, hilum.ChildOptions { negate_requirements: true })
    let m = c.parse(["info", "--id", "7", "--pair", "a", "b", "--pair=c,d"])?
    assert m.value_groups(cli.ROOT_CMD, "pair") == [["a", "b"], ["c", "d"]]
    assert m.values(cli.ROOT_CMD, "pair") == ["a", "b", "c", "d"]
    assert m.occurrences(cli.ROOT_CMD, "pair") == 2
    assert m.indices(cli.ROOT_CMD, "pair") == [5, 7]
}
```

`value_groups` keeps each selected occurrence together after splitting and
normalization. A bare option with `default_missing` contributes one group.
An environment value or fallback contributes one group and zero hits.
An absent field without a default has no groups. Flags and counters expose
their resolved scalar; `last_wins` keeps only the winning group. Each
positional word is a hit. Fixed arity repeats the final word's index for
each slot. A named range records its first word's index, including the
option itself for an attached value.

`negate_requirements` defaults to `false`. A named or external child can
waive its immediate parent's required fields, conditional requirements,
dependencies and required group membership. The parent's own unnamed
action still needs them. Supplied values, conflicts, exclusive groups and
the child's own rules remain checked.

### Arguments and matches

| Declaration | Behavior |
| --- | --- |
| `.Set` (default) | One occurrence. `last_wins: true` keeps the last occurrence. |
| `.Append` | Accumulate values in order. `delimiter: ","` splits each word, including fallbacks, and preserves empty pieces. |
| `.SetTrue`, `.SetFalse` | Boolean switches with implicit defaults of false and true respectively. |
| `.Count` | `-vvv` gives 3 for `short: "v"`. The value saturates at 255. |
| `.Help`, `.HelpLong`, `.Version` | Additional spellings for informational requests. |
| `positional: true` | Consume an operand in declaration order. Put a repeating operand last. `--` ends option scanning. |
| `arity: 2` | Take two words per named occurrence. Read the result as a pair or list. |
| `default_missing: "auto"` | Bare `--mode` selects `auto`; `--mode=warm` supplies an explicit value. |

Use unique field IDs and spellings per scope. Short names are one ASCII
character. Long aliases omit the leading `--`. Use `dependencies` and
`conflicts` with sibling IDs. A group allows at most one member by default;
`multiple: true` permits several. `required: true` asks for at least one.
Environment values participate in these rules; defaults do not select group
members. For a required field with an alternative, put the conflict on the
required field.

`parser` checks each resolved piece: `.Text`, `.NonEmpty`, `.Boolean`,
`.Signed {}`, `.Unsigned {}` or `.Choices { names: ["warm", "cool"],
ignore_case: true }`. Numeric bounds are inclusive. `ignore_case` covers ASCII.
`.UnicodeChoices { names: ["Évora"] }` uses Unicode simple lowercase with no
normalization. Both return the declared spelling. `m.read<T>(scope, id)` uses `cli.Value`,
including `Option<T>`, `Vec<T>` and value enums. `values` returns normalized
strings; `source` distinguishes `.CommandLine`, `.Environment`, `.Default`
and absence. `occurrences` counts original hits and `indices` gives their
one-based argument positions before delimiter expansion.

For eager domain checks use `.Custom { validate: check }`. Supply a pure
function taking one `str` and returning `Option<cli.ValueError>`. For example,
`priv fn check(s: str) -> Option<cli.ValueError> { hilum.validate<u16>(s) }`
checks each piece before `parse` returns. The same adapter works with your
own scalar `cli.Value` implementation. Read the typed result with `m.read`.

## Preserve POSIX path bytes

Declare a path with `parser: .OsPath`. Pass the argument bytes after the
executable name to `parse_bytes` or supply text environment values with
`parse_bytes_with`. A global option may appear after the child name. Read
it from its declaring scope.

```blood
namespace app

pub fn destination(words: Vec<std.bytes.Bytes>) -> Option<std.path.OsPath> fails { cli.Usage } {
    let c = hilum.Command.new(cli.Header { name: "parcel" })
    c.arg(cli.ROOT_CMD, hilum.Arg {
        id: "destination", parser: .OsPath, env: "OUT_DIR",
        scope: .Global, conflicts: ["discard"],
    })
    c.arg(cli.ROOT_CMD, hilum.Arg { id: "discard", action: .SetTrue })
    let _ = c.sub(cli.ROOT_CMD, "send", [], "Dispatch a parcel")
    let m = c.parse_bytes_with(words.view_of(), [cli.EnvVal { name: "OUT_DIR", value: "queue" }])?
    m.path(cli.ROOT_CMD, "destination")
}

test "a filename can end in a non-UTF-8 byte" {
    let send = std.bytes.Bytes.new()
    send.push_str("send")
    let option = std.bytes.Bytes.new()
    option.push_str("--destination")
    let name = std.bytes.Bytes.new()
    name.push_str("out/")
    name.push_byte(255)
    let words: Vec<std.bytes.Bytes> = [send, option, name]
    let path = destination(words)? ?? std.path.OsPath.new()
    assert path.eq_bytes(words[2].view_of())
}
```

`path` returns the last selected path. `paths` returns all selected paths in
argument order. `source` reports `.CommandLine`, `.Environment` or `.Default`.
Use `path_groups` for ordered lists of paths per occurrence. Named path
options support fixed arity or a word range and `.Append`. A delimiter
splits the original bytes, including empty pieces. Paths reject embedded NUL. Option
names, text fields and external command names require UTF-8. If any selected
path contains non-UTF-8 bytes, `values` and `value_groups` return empty
lists and `read<T>` raises `cli.Usage`; the path accessors retain all bytes.

## Derive a record

```blood
namespace app

@derive(Copy, cli.Value)
pub enum Finish { Matte, Gloss }

@derive(cli.Command)
pub struct Label {
    @cli.Command(short: "f", default: "matte")
    pub finish: Finish,
    @cli.Command(positional: true)
    pub title: str,
}

test "one argument may contain spaces" {
    let label = hilum.parse<Label>(["-f", "gloss", "North bank"])?
    assert label.finish is .Gloss
    assert label.title == "North bank"
}
```

An annotated enum describes subcommands. The generic functions use the
attributes on the type itself. `hilum.parse_env<Label>()?` needs `std.sys.Env`
and reads the provider's arguments and annotated environment variables.
It returns `value` and the native `matches`; `cli.count_hits` distinguishes
explicit input from a fallback. For POSIX filenames use a `cli.RawOperand`
or `std.path.OsPath` field and `hilum.parse_bytes<T>(words.view_of())` on
a `Vec<std.bytes.Bytes>`. Text fields require UTF-8.

## Handle requests and errors

Inspect `u.kind` in a `catch` arm. `.Help { level }`, `.Version` and
`.Completion { shell }` carry exit code 0. `.Error { err }` carries code 2;
match `err` for `.InvalidValue`, `.Conflict`, `.Duplicate`, `.MissingRequired`,
`.MissingValue` and other `cli.ParseError` cases. `u.message` contains the
rendered response and `u.usage` describes the command.

Render directly with `c.usage(scope)` or `c.help(scope, .Long)`. `.Short`
condenses the page and `.All` includes hidden rows. `c.wrap(60)` sets the
help width in terminal cells; zero disables wrapping. `hilum.render(u, true)`
adds ANSI emphasis to the usage heading and first error line after wrapping.
Pass `false` for plain output. Scripts and version messages stay unchanged.
`c.complete(.Bash)`,
`.Zsh` and `.Fish` generate shell scripts from trusted command metadata.
Pass already-tokenized arguments to the parser; the shell handles quoting.
Use a choice list for candidates containing spaces or apostrophes. In Bash,
`--trail cedar\ r` followed by Tab selects `cedar ridge` over `cedar grove`
as one argument. Positional choices accept the same escaped spaces.

For a `Command` in Fish, `atlasbook --format pocket har` can complete
`harbor map` as the first positional choice. The root command counts fixed
option values separately, including attached values and short options.
With `default_missing`, a bare option takes no following word. For a pair,
`--sheet=a b` consumes both values. Hidden options count when typed but
aren't offered. `--` ends child selection and still allows a positional.
Once a positional or child command appears, the root suggestions stop. Native
help and completion use the underlying command declarations: they can list
parent options marked local and do not express conditional rules or ranges.

Run `blood test` in this directory. The fixtures use synthetic argument
vectors and explicit environment entries.

## Update a selection or dispatch by executable name

```blood
namespace app

test "change a display setting without repeating the item" {
    let c = hilum.Command.new(cli.Header { name: "shelf" })
    let show = c.sub(cli.ROOT_CMD, "show", ["view"], "Display one item")
    c.arg(show, hilum.Arg { id: "key", required: true })
    c.arg(show, hilum.Arg { id: "width", parser: .Unsigned { low: 1 }, fallback: .Some("40") })
    let m = c.parse_multicall(["/bin/view", "--key=card"])?
    c.update(mut m, ["show", "--width=72"])?
    assert m.values(show, "key") == ["card"]
    assert m.read<u64>(show, "width")? == 72
}
```

`parse_multicall` takes the **complete** text argument vector. The program
basename runs the root parser: `shelf show --key=card`. An exact child
name or alias selects that child directly: `view --key=card`. Only `/`
separates path components. The basename must be present; unknown names
raise `UnknownSubcommand` even when inference or external children are
enabled. Help, usage and indices use the canonical command line, with
the child name in slot one. No executable is launched.

`update` takes words **after** the executable name. Use matches from the
same unchanged declaration. Name the child to change its fields; a root
update keeps the selected child. Switching branches drops the old child's
values. Each supplied field replaces its entire selection, including
repeated groups and counts. Omitted command-line and environment choices
keep their values, sources and positions in the vector that supplied them.
Only surviving choices in the active command can override another field.
When an override loses, its other siblings regain their usual defaults
and requirements. Defaults use the merged choices. No environment
is read or refreshed. Existing byte paths survive text updates; use a fresh
byte parse to supply new non-UTF-8 values.

Invalid arguments, conflicts, missing requirements, help and version exits
leave the original matches untouched. Handle `cli.Usage` as for `parse`.
