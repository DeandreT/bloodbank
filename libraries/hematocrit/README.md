# hematocrit

Compress and decode raw DEFLATE, zlib and gzip in Blood 0.0.26. The library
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
block, the selected history and at most one generated block with framing
waiting for delivery. `pending_output()` counts unsent whole bytes,
including the header. Bounded calls reject serialized headers over 256 KiB;
the constructor serializes caller-provided metadata, so bound it before
construction. `total_out()` counts only bytes appended to the caller's
vector. `reset()` discards any pending work, counters and preset history.
Encoders retain format, level and history size and restore default metadata.
Decoders retain format, history size, limits and member mode.

## Select a history size

The default is 15 bits (32 KiB). Choose 9 through 15 bits for a maximum
backward distance of `2^bits` bytes. Constructors reject any other setting
with `.InvalidWindow`. `window_bits()` reports the configured setting.

```blood
namespace sample

pub fn small_record(data: [u8]) -> Vec<u8> fails { hematocrit.Error } {
    let e = hematocrit.Encoder.with_window_bits(.Zlib, 6, 9)?
    let wire: Vec<u8> = []
    let _ = e.push(data, .Finish, mut wire)?
    let d = hematocrit.Decoder.with_window_bits(.Zlib, hematocrit.Limits {}, 9)?
    let out: Vec<u8> = []
    let _ = d.push(wire, mut out)?
    let _ = d.finish()?
    out
}
```

The zlib header advertises the selected size in CINFO. A decoder refuses
a larger advertised window with `.WindowLimit` and honors smaller advertised
distances. Raw DEFLATE and gzip carry no size declaration. In every format,
a reference beyond available history fails with `.InvalidBlock`. For gzip
metadata use `Encoder.gzip_with_window_bits(level, header, bits)`. For a
sequence use `Decoder.multi_gzip_with_window_bits(limits, bits)`.

History limits govern matching and the decoder ring. The encoder still
stages blocks up to 32 KiB and uses separate match tables. A smaller history
does not set an overall memory limit.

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

## Reuse a destination slice

`decoder.push_into(input, mut dst)` writes directly into `dst`. Only
`dst[0..step.written]` belongs to this call. The decoder retains no view
of the destination. Reuse the same buffer on every call, advancing input
by `step.consumed`. A zero-length destination returns `.NeedOutput` with
zero progress on an open decoder. Supply room before trying again.

```blood
namespace sample

pub fn count_record(record: [u8]) -> u64 fails { hematocrit.Error } {
    let decoder = hematocrit.Decoder.new(.Raw, hematocrit.Limits {})
    let buf = [0u8; 1024]
    let at: u64 = 0
    loop {
        let step = decoder.push_into(record[at..record.len()], mut buf)?
        at += step.consumed
        // Process only the first step.written bytes here.
        if step.status == .StreamEnd { break }
        if step.status == .NeedInput { break }
        if !step.progressed() { fail .InvalidProgress }
    }
    let _ = decoder.finish()?
    if at != record.len() { fail .TrailingBytes }
    decoder.total_out()
}
```

This example expects exactly one raw record. To read an embedded stream,
keep the suffix starting at `at` on `.StreamEnd`. On `.NeedOutput`, call
again even if the input suffix is empty. On `.NeedInput`, supply more
input or check `finish()` at EOF. The member and dictionary rules below
also apply. Earlier output stays provisional until integrity checks pass.
On failure discard the output and reset the decoder before a new stream.

You can alternate `push_into` with `push_bounded` on the same decoder.
The vector method appends; the slice method starts at index zero. Both
use the same history, input staging, tables, limits and counters. Slice
output needs no temporary payload storage.

Run `blood test slice_tests.blood` for the complete examples, or select
`blood test slice_tests.blood -k "two byte slices"` for the guarded buffer.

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
checksum. The decoder retains its configured window, code tables and unfinished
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
Use `Encoder.with_window_dictionary(format, level, bits, bytes)` to select
both settings. The identifier covers the entire dictionary; only its final
window of bytes is available for matches.
Raw DEFLATE requires both endpoints to agree on history out of band. Gzip
does not accept a preset.

## Count bytes and compute CRC-32

`Crc` computes the IEEE CRC-32 of bytes supplied to `update`. `combine`
appends an independently computed suffix in order, without retaining either
payload. `amount()` wraps modulo 2³². Combination uses the suffix length
in bytes up to the 64-bit length limit.

```blood
namespace sample

pub fn joined_checksum() -> u32 {
    let start = hematocrit.Crc.new()
    start.update(b"north")
    let end = hematocrit.Crc.new()
    end.update(b"bound")
    start.combine(end)
    start.sum()
}
```

* `CrcSource.new(move source)` implements `Source`. Its `fill()` peeks into
  an 8 KiB buffer. `consume(n)` counts the selected prefix; `read(mut dst)`
  counts bytes copied into the destination. `into_buffered()` preserves
  unread bytes. Wrap an existing buffer with `CrcSource.buffered(move buf)`.
* `CrcSink.new(move sink)` implements `Sink`. `write(bytes)` updates only
  the acknowledged prefix. Advance by the returned count and retry the
  remaining suffix after an interruption. Zero writes, failed writes and
  `flush()` leave the count unchanged. Recover the sink with `into_inner()`.
* Both expose a `checksum()` snapshot. `reset()` clears only the checksum
  and count, preserving the stream position and any unread bytes. The
  counter measures transfers at the wrapper's own boundary. An outer
  reader can prefetch bytes beyond a record. To count exactly one record,
  peek through `CrcSource.fill()` and consume only the decoder's `consumed`
  count, or wrap the destination to measure delivered output.

## Implementation and checks

Complete payloads at the default window use `std.compress.deflate` for
compression. Smaller windows and streaming blocks with history use fixed
Huffman codes and a bounded match search,
with a stored-block fallback. The incremental decoder handles stored,
fixed and dynamic blocks, validating distances and wrapper checksums.
The tests include wire vectors, independent standard-library decoding,
bytewise input, bounded output and damaged streams. Run `blood test` from
the package root.

MIT licensed. See [LICENSE](LICENSE).
