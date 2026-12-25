# Hilum

Hilum parses command lines in Blood 0.0.23. Give it the words **after** the
executable name, with each argument in its own string. Parsing returns a value
or raises `cli.Usage`. The caller decides what to print and when to exit.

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
ignore_case: true }`. Numeric bounds are inclusive. Case folding covers ASCII
and returns the declared spelling. `m.read<T>(scope, id)` uses `cli.Value`,
including `Option<T>`, `Vec<T>` and value enums. `values` returns normalized
strings; `source` distinguishes `.CommandLine`, `.Environment`, `.Default`
and absence. `occurrences` counts original hits and `indices` gives their
one-based argument positions before delimiter expansion.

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
attributes on the type itself. For POSIX filenames use a `cli.RawOperand`
or `std.path.OsPath` field and `hilum.parse_bytes<T>(words.view_of())` on
a `Vec<std.bytes.Bytes>`. Text fields require UTF-8.

## Handle requests and errors

Inspect `u.kind` in a `catch` arm. `.Help { level }`, `.Version` and
`.Completion { shell }` carry exit code 0. `.Error { err }` carries code 2;
match `err` for `.InvalidValue`, `.Conflict`, `.Duplicate`, `.MissingRequired`,
`.MissingValue` and other `cli.ParseError` cases. `u.message` contains the
rendered response and `u.usage` describes the command.

Render directly with `c.usage(scope)` or `c.help(scope, .Long)`. `.Short`
condenses the page and `.All` includes hidden rows. `c.complete(.Bash)`,
`.Zsh` and `.Fish` generate shell scripts from trusted command metadata.
Pass already-tokenized arguments to the parser; the shell handles quoting.

Run `blood test` in this directory. The fixtures use synthetic argument
vectors and explicit environment entries.
