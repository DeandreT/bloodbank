# hematocrit

Compress and decode raw DEFLATE, zlib and gzip in Blood 0.0.23. The library
works on byte slices and appends to caller-owned vectors. It needs no host
services. Levels range from `0` (stored) through `FAST` (1),
`DEFAULT_LEVEL` (6) and `BEST` (9).

```blood
namespace sample

pub fn round_trip() -> Vec<u8> fails { hematocrit.Error } {
    let data: Vec<u8> = [0, 255, 0, 1]
    let wire = hematocrit.encode(.Zlib, data, hematocrit.FAST)?
    hematocrit.decode(.Zlib, wire, hematocrit.Limits { output: 4 })?
}
```

`decode` expects exactly one complete stream. For a stream embedded in a
larger message, `decode_prefix` returns `bytes`, the first unused byte offset
`consumed`, and `header` (meaningful for gzip). `decode_members` concatenates
all gzip members and requires every byte to belong to a valid member.

## Send a gzip member in two parts

```blood
namespace sample

pub fn record() -> Vec<u8> fails { hematocrit.Error } {
    let h = hematocrit.Header {
        filename: std.bytes.of_str("sample.bin"), mtime: 42, check: true,
    }
    let writer = hematocrit.Encoder.gzip(6, h)?
    let wire: Vec<u8> = []
    let _ = writer.push(b"north ", .Sync, mut wire)?
    let _ = writer.push(b"shore", .Finish, mut wire)?
    wire
}
```

`.None` buffers up to 32 KiB. `.Partial` exposes pending input by starting
an empty fixed-code block; up to seven bits can carry into the next block.
`.Sync` emits pending bytes and aligns to a byte boundary; `.Full` also
clears the match history. `.Finish` seals the
stream, including any trailer. `finish(mut wire)` does the same with empty
input. `set_level` affects subsequent block emission. The header records the
initial level. A finished encoder rejects further writes.

Gzip `Header` accepts raw filename, comment and extra bytes. Filename and
comment cannot contain zero. Extra data is limited to 65,535 bytes. `check`
requests a header CRC. Treat received filenames as untrusted labels.

## Bounded compression

`encoder.push_bounded(input, flush, budget, mut out)` appends at most
`budget` bytes. Advance by `step.consumed`, keep the same flush request and
repeat on `.NeedOutput`, even when the input suffix is empty. A zero budget
returns `.NeedOutput` with both counts zero. `step.progressed()` checks
whether either count changed. `.NeedInput` with no progress means the
encoder needs data or a flush. Finish is complete only at `.StreamEnd`.

Each bounded call accepts at most 32 KiB. The encoder holds one input
block, a 32 KiB history and at most one generated block with framing
waiting for delivery. `pending_output()` counts unsent whole bytes,
including the header. Bounded calls reject serialized headers over 256 KiB;
the constructor serializes caller-provided metadata, so bound it before
construction. `total_out()` counts only bytes appended to the caller's
vector. `reset()` discards any pending work, counters and preset history.
Encoders retain format and level and restore default metadata. Decoders
retain format, limits and member mode.

## Pull, peek and write

Run `blood test example_tests.blood` for the [framed record example](example_tests.blood).
It writes a gzip record, reads it three bytes at a time and recovers the
following byte. Both adapter directions accept either `Encoder` or `Decoder`.

* `Reader.new(move codec, move source)` pulls from a `Source`. Implement
  `read_some(mut source, mut dst)` with short reads, returning zero only
  at EOF. `ByteSource.new(move bytes)` reads an existing vector. Retry an
  interrupted read with the same reader.
* `reader.read(budget, mut out)` appends up to the requested count. Read
  with positive budgets until it returns zero to check EOF. `reader.fill()`
  borrows the current output without advancing; `reader.consume(n)` advances
  it. A reader stages 8 KiB each of source and transformed output.
* `reader.into_buffered()` preserves unread input for
  `Reader.buffered(move codec, move input, extent)`. The extent caps how
  many source bytes the next codec may consume. Set it to the combined
  member length when a multi-member gzip record has a suffix, or use
  `std.u64.MAX` to read through physical EOF. `buffered.into_parts()`
  returns the source and unread prefix; process that prefix first.
* `WriteStream.new(move codec, move sink)` stages up to 8 KiB beyond the
  codec. `write(input)` first delivers previous output, then accepts a
  prefix of the new input. `Step.written` counts transformed bytes staged.
  Advance only by `consumed`; retry the suffix on `.NeedOutput`. A single
  decoder returns `.StreamEnd` before any following bytes.
* Implement `Sink.write_some` by returning the accepted prefix length
  and `Sink.flush_sink` by flushing the transport. A vector is a sink.
  Zero on a nonempty write raises `.WriteZero`. An I/O error must accept
  no bytes in that individual call. Report partial progress before errors.
  Retry the same operation after transient I/O failures: `write(input)`,
  `flush(mode)` or `finish()`. The adapter remembers delivered prefixes.
  A decoder flush drains available bytes; `finish()` also validates EOF.
  After `finish()` succeeds use `into_inner()` to recover the sink.
  Early extraction abandons pending output. Discard provisional output
  on codec integrity or truncation errors.

## Receive concatenated members with a small output buffer

```blood
namespace sample

pub fn receive(wire: [u8]) -> u64 fails { hematocrit.Error } {
    let reader = hematocrit.Decoder.multi_gzip(hematocrit.Limits { output: 1048576 })
    let chunk: Vec<u8> = []
    let at: u64 = 0
    loop {
        chunk.clear()
        let step = reader.push_bounded(wire[at..wire.len()], 4096, mut chunk)?
        at += step.consumed
        // Process chunk here, keeping results provisional until finish succeeds.
        if step.status != .NeedOutput { break }
    }
    let _ = reader.finish()?
    reader.total_out()
}
```

For one stream construct `Decoder.new(format, limits)`. Use `push(input,
mut out)` to accept all available output or `push_bounded(input, budget,
mut out)` to limit bytes appended per call. Always advance by `consumed`.
`written` excludes any previous contents. `total_in()` and `total_out()`
count accepted and emitted bytes across successful calls.

* `.NeedInput`: supply more bytes or call `finish()` at EOF.
* `.NeedOutput`: call again with a positive budget, even with empty input.
* `.NeedDictionary`: install the requested preset before resuming.
* `.MemberEnd`: a multi-member reader is between members. It can accept
  more input or finish. `member_count()` counts validated members.
* `.StreamEnd`: one stream has ended. Keep any unconsumed suffix.

Always check `finish()` at EOF. It catches incomplete headers, blocks and
trailers. A later checksum or size failure invalidates earlier output.
Discard the decoder and provisional bytes on error. Raw streams have no
checksum. The decoder retains a 32 KiB window, code tables and unfinished
input. `Limits` defaults to 64 MiB aggregate output, 1,000,000 blocks,
4,096 members and 256 KiB per gzip header. Zero is a hard limit. Bound
compressed input separately when accepting untrusted messages.

## Preset history

Use `Encoder.with_dictionary(.Zlib, level, bytes)` and call
`decoder.set_dictionary(bytes)?` before the first push. Alternatively,
`push_bounded` and `WriteStream.write` can stop after the six-byte zlib
header with `.NeedDictionary`. `Reader` reports `.DictionaryRequired`
and retains the suffix. Inspect `needed_dictionary()` and call
`set_dictionary(bytes)` on the same object. A mismatch at this point
leaves the request open for correction. `dictionary_id`
reads the optional Adler-32 identifier from a zlib header (up to six bytes).
The identifier covers the entire dictionary; matches use its final 32 KiB.
Raw DEFLATE requires both endpoints to agree on history out of band. Gzip
does not accept a preset.

## Implementation and checks

Complete payloads use `std.compress.deflate` for compression. Streaming
blocks with history use fixed Huffman codes and a bounded match search,
with a stored-block fallback. The incremental decoder handles stored,
fixed and dynamic blocks, validating distances and wrapper checksums.
The tests include wire vectors, independent standard-library decoding,
bytewise input, bounded output and damaged streams. Run `blood test` from
the package root.

MIT licensed. See [LICENSE](LICENSE).
