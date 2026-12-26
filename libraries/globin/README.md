# globin

Encode binary data as printable text with the six-bit alphabets from RFC 4648.
The package targets Blood 0.0.23. It accepts byte slices, including strings
and byte vectors. Decoding returns arbitrary bytes.

```blood
test "encode a short ticket" {
    let ticket: Vec<u8> = [251, 255]
    let e = globin.url_unpadded()
    assert e.encode(ticket) == "-_8"
    assert e.decode("-_8")? == ticket
    assert globin.standard().encode(ticket) == "+/8="
}
```

## Dependency permissions

Blood 0.0.23 checks both `globin.Stdin` and `globin.Stdout` when it checks
an external package, even if you only call `encode` or `decode`. Include
`.Stdio` in your package's `caps` and grant only `.Stdio` on the direct
`globin` dependency. For example, with both packages in one workspace:

```blood
Package {
    name: "tickets"
    caps: [.Stdio]
    deps: [Dep { name: "globin", caps: [.Stdio] }]
}
```

The revision below is a basic example. If you use additional APIs, pin a
commit that contains them.

For Git, add this field to the `globin` dependency above:

```blood
source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "18ea1a46f94702c5d33b9d1a18c681278c72ab75", path: "libraries/globin" }
```

A direct dependency needs no separate `Grant`. If globin is only transitive,
approve `.Stdio` along its dependency path in the root `grants`, for example
`Grant { via: ["tickets", "globin"], caps: [.Stdio] }` in `workspace.blood`
or, without a workspace, the root `package.blood`.

These declarations supply no live I/O provider. In-memory operations use
no host services. The standard stream adapters require an explicit
`std.sys.Stdio` provider; use `std.sys.Stdio.Capture` in tests.

## Choose a format

| Engine | Last two symbols | Padding on output and input |
| --- | --- | --- |
| `standard()` | `+/` | Canonical |
| `url()` | `-_` | Canonical |
| `standard_unpadded()` | `+/` | Absent |
| `url_unpadded()` | `-_` | Absent |

`Alphabet.parse` takes exactly 64 distinct bytes from ASCII 32 through 126,
excluding `=`. The first symbol represents zero. `to_str()` gives the ordered
symbols back. `Alphabet` also provides `standard`, `url`, `imap`, `bin_hex`,
`crypt` and `bcrypt` tables. These select only the symbol order.

An engine owns its alphabet. Methods borrow the engine, so you can reuse it
across calls. Each stream keeps its own snapshot. Use `a.clone()` when you
need to place the same custom alphabet in two engines.

```blood
test "accept shorter suffixes but emit canonical padding" {
    let a = globin.Alphabet.parse("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789~.")?
    let e = globin.Engine {
        alphabet: a
        config: globin.Config { padding: .Optional }
    }
    assert e.encode(e.decode("aQ=")?) == "aQ=="
}
```

`Config.pad` controls encoding. `Config.padding` controls decoding:
`.Canonical` requires every necessary `=`, `.Forbidden` accepts none, and
`.Optional` accepts any count up to the canonical count. All modes reject
interior or excess padding. `allow_discarded_bits` defaults to false. Turning
it on lets distinct strings decode to the same bytes.

## Sizes and storage

`e.encoded_len(n)` returns the exact size or `None` on overflow.
`globin.decoded_len_estimate(n)` rounds up to whole triples. The actual
decoded length suffices even if the estimate is larger.

```blood
test "write into caller storage" {
    let dst: [u8; 8] = [0; 8]
    let e = globin.standard()
    let n = e.decode_into("aWNl", mut dst[0..3])?
    assert e.encode(dst[0..n]) == "aWNl"
}
```

`encode_into` and `decode_into` return a byte count and can fail with
`OutputTooSmall`. Encoding checks capacity first. Decoding may have written
complete triples before a failure. `append_encoded` extends a `str` and
`append_decoded` extends a `Vec<u8>` without clearing its prefix.
If the destination must stay intact on malformed input, use `decode` and
commit its returned bytes only after success.

`DecodeError.InvalidByte` identifies a byte outside the alphabet or the first
misplaced `=`. `InvalidLastSymbol` identifies nonzero discarded bits. Both
carry a zero-based byte offset and the original byte. `InvalidLength` counts
symbols when only one remains in the last group. `InvalidPadding` signals
a policy mismatch. The decoder skips no whitespace.

### Choose how a slice receives output

`decode_into` uses `BufferPolicy.Groups`. It parses in order and commits
each complete group only when all its output fits. To allow a validated
last group to fill the remaining bytes, choose `.BytewiseTail` explicitly:

```blood
test "keep the first four decoded bytes" {
    let e = globin.standard()
    let dst: [u8; 4] = [0; 4]
    let short = try {
        let _n = e.decode_into_policy("aWNlZml4", mut dst[0..4], .BytewiseTail)?
        false
    } catch {
        globin.OutputTooSmall {} => true,
        err => fail err
    }
    assert short
    assert std.text.from_utf8_slice(dst[0..4])? == "icef"
}
```

`.BytewiseTail` checks an isolated final non-padding symbol first when the
input length leaves a remainder of one modulo four. An unknown symbol there
fails immediately. The decoder then checks capacity for every group before
the last. Insufficient space at that stage yields `OutputTooSmall` without
writing or parsing the prefix. Complete 32-symbol blocks in the prefix
commit eight symbols at a time; the remaining prefix commits by quartet.
The final group must pass validation before any of its bytes are written.
If only part fits, the available bytes are written and `OutputTooSmall`
is returned. No policy rolls back prior writes.

### Supply a decoding strategy

`GroupDecoder` lets callers change the six-bit mapping and validate the
last partial group. The engine handles padding, group lengths, packing and
record-relative offsets. `digit` receives each original non-padding byte
and its offset. Return `None` to reject it; values above 63 are also invalid.
Use the supplied offset for position-dependent mappings because the
bytewise policy can inspect the last symbol first.

```blood
@derive(Copy)
priv struct ReversePair {}

impl globin.GroupDecoder for ReversePair {
    fn digit(mut _s: ReversePair, e: globin.Engine, byte: u8, _at: u64) -> Option<u8> {
        if byte == '/' { return .Some(62) }
        if byte == '+' { return .Some(63) }
        e.digit_value(byte)
    }
    fn validate_tail(mut _s: ReversePair, tail: globin.Tail) fails { globin.DecodeError } {
        tail.validate()?
    }
}

test "use one mapping for a slice and a bounded input" {
    let e = globin.standard()
    let mapping = ReversePair {}
    let dst: [u8; 2] = [0; 2]
    assert e.decode_into_with("/+8=", mut dst[0..2], .Groups, mut mapping)? == 2
    assert dst[0] == 251 && dst[1] == 255
    let input = globin.ByteCursor.new(std.bytes.of_str("/+8=!"))
    let r = e.read_extent(move input, 4)
    assert r.read_with(mut dst[0..2], mut mapping)? == 2
    r.finish_with(mut mapping)?
}
```

`validate_tail` owns the discarded-bit policy. Call `tail.validate()` to
honor the engine setting. `tail.at` and `tail.byte` identify the original
last symbol; `tail.discarded` contains its unused low bits. A rejected tail
emits no bytes. Use the same strategy for every `read_with` and `finish_with`
on one extent. The reader remembers terminal errors across retries.
`AlphabetDecoder` uses the configured alphabet and tail policy. The owned
vector, incremental `Decoder` and service `Reader` use that default.

## Incremental input and output

The writer example captures all output in memory.

```blood
test "split the last group" {
    let d = globin.standard().decoder()
    let dst: Vec<u8> = []
    d.feed("aWNla", mut dst)?
    d.feed("Q==", mut dst)?
    globin.Decoder.finish(move d, mut dst)?
    assert dst == std.bytes.of_str("icei")
}

test "send text in two writes" {
    provide { std.sys.Stdio.Capture, globin.Stdout } {
        let w = globin.standard().writer()
        w.write_all("i")?
        w.flush()?
        w.write_all("c")?
        w.finish()?
        assert std.sys.Stdio.Capture.stdout_text()? == "aWM="
    }
}
```

`feed` emits complete triples. Always call `finish` to validate the suffix
and emit any remaining bytes. Discard a decoder after a decoding error.
For pull access, provide `globin.Stdin` over `std.sys.Stdio` or implement
`globin.Input.receive`. Append a chunk to the supplied empty buffer and leave
it empty at EOF. Call `e.reader().read` on a stored reader with a mutable
slice. Each read returns up to three bytes; zero on a nonempty slice means EOF.

Keep the same `Output` provider throughout a writer's lifetime. `write`
returns the number of bytes accepted, up to three. Retry the same slice on
an I/O error. `write_all` loops for convenience; use `write` when you need
the precise input position after an error. `flush` preserves a partial
triple. Explicit `finish` writes the suffix and closes the writer on success.
Retry a failed `finish` to resume without resending accepted bytes.

Custom `Output.send` implementations return `Some(n)` for a written prefix,
`None` for an interruption with no progress, or fail with `std.sys.IoError`.
The writer retries interruptions. Zero progress and impossible counts raise
`WriteError.WriteZero` and `WriteError.InvalidCount`. The provider's `flush`
operation should handle transient interruptions internally.

## Decode consecutive records

When a protocol supplies each record's **encoded byte length**, include its
padding in that length. `read_extent` owns the input and stops at the declared
boundary. Use `ByteCursor` when one upstream read already contains several
records:

```blood
test "read two records and recover the delimiter" {
    let input = globin.ByteCursor.new(std.bytes.of_str("aQ==aWM=!"))
    let e = globin.standard()
    let dst: [u8; 3] = [0; 3]
    let first = e.read_extent(move input, 4)
    assert first.read(mut dst[0..3])? == 1
    first.finish()?
    let rest = globin.ExtentReader.into_source(move first)
    let second = e.read_extent(move rest, 4)
    assert second.read(mut dst[1..3])? == 2
    second.finish()?
    assert std.text.from_utf8_slice(dst[0..3])? == "iic"
    let tail = globin.ExtentReader.into_source(move second)
    assert tail.position() == 8
    assert std.text.from_utf8_slice(tail.unread())? == "!"
}
```

For longer records, call `read` repeatedly with a nonempty destination.
Each call returns up to three bytes. A zero count confirms the validated
end. An empty destination always returns zero without advancing. The reader
drains pending output before asking for more input. Stage the result until
validation succeeds if your application must publish whole records.

`finish()` checks completion without reading the source. On `NeedInput` or
`NeedOutput`, resume `read` with space for output. Early EOF yields
`Truncated`. Malformed data yields a record-relative `DecodeError`, also
observable through `finish`. `into_source` can abandon a failed record:
it returns the source at the fetched position without draining the record.
On early extraction, account for any unfetched portion before parsing the
next record. A successful finish leaves the next byte untouched.

`progress()` counts encoded bytes fetched, encoded bytes accepted by the
decoder (including padding), and decoded bytes delivered to the caller.
An invalid symbol can leave the fetched count ahead of the accepted count
within one group. Final validation can reject an already accepted suffix.

For a streaming source, implement `ByteSource.receive` and fill only the
provided slice. Its length never exceeds the remaining record or current
group. Return `Some(n)` for a short or full read, `Some(0)` for EOF, or
`None` to retry an interruption immediately. Report `std.sys.IoError` with
`WouldBlock` to pause. Failed attempts must consume nothing; retry the same
reader after recovery. Overreported lengths raise `InvalidCount`.

## Own the destination

`with_sink` takes ownership of a `ByteSink`. The built-in `std.bytes.Bytes`
sink collects output in memory. It can already contain a prefix.

```blood
test "recover the buffer after the final group" {
    let buffer = std.bytes.Bytes.new()
    buffer.push_str("a:")
    let w = globin.standard().with_sink(move buffer)
    w.write_all("f")?
    w.flush()?
    w.finish()?
    let done = globin.Encoder.into_sink(move w)
    assert done.to_str()? == "a:Zg=="
}
```

`Encoder.write` and `write_all` follow the same partial-write rules as
`Writer`. A sink implements `send` and `flush` with `std.sys.IoError`.
`send` returns `Some(n)` for a positive accepted prefix or `None` for a
retryable interruption. An error must accept no bytes in that attempt.
Return a `WouldBlock` error if the caller needs to wait before retrying.
`flush` must handle interruptions internally and propagate any failure.

After `finish` begins, only another `finish` or `into_sink` is valid.
Retry `finish` after transient failure, including a failed final flush.
The stream tracks each accepted prefix. `into_sink` performs no writes:
early extraction abandons pending bytes. Dropping the adapter also skips
finalization. Always check `finish` when you need the complete output.

For a custom alphabet, use `with_sink` on the configured engine. To supply
your own group encoder, implement `globin.GroupEncoder` and construct
`globin.Encoder.new(move codec, move sink)`. Each `encode_group` receives
one to three input bytes and four writable bytes. Fill and return four
bytes for a triple. For a shorter final group, return the input length plus
one or pad to four. The adapter checks the count; the codec owns symbol
selection and padding. This extension applies to streaming encoding only.

## Format on demand

`display` borrows both the engine and input. Its `std.Show` implementation
appends directly to the formatting destination, one group at a time.

```blood
test "embed an encoded value" {
    let e = globin.standard()
    let bytes = std.bytes.of_str("f")
    let shown = e.display(bytes)
    assert "a:$shown" == "a:Zg=="
}
```
