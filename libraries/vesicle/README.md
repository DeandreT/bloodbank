# Vesicle

Read one uncompressed `070701` cpio archive from a borrowed byte slice.
Vesicle uses Blood 0.0.27, has no package dependencies and needs no host
capabilities. It never opens paths or extracts files.

## Find the end of an archive

```blood
namespace sample

pub fn archive_size(bytes: [u8]) -> u64 fails { vesicle.Error } {
    let input = vesicle.Reader.new(bytes, vesicle.Limits {
        entries: 64, name: 256, data: 4096,
        total_names: 2048, total_data: 65536,
    })
    loop {
        if input.next()? is .Trailer(end) { return end }
    }
}
```

`next()` yields `.Entry(entry)` or `.Trailer(end)`. Inspect `entry.name`
and `entry.data` while the input is alive. Names are bytes, with no UTF-8
or path checks. `entry.name_size` includes the terminator. `entry.mode`
includes the file type. The reader exposes the remaining metadata as
unsigned 32-bit fields. A failure leaves the cursor and budgets unchanged.

For example, a 110-byte header declaring name size 2 and data size 3,
followed by `a`, a zero byte, `abc` and a zero byte, occupies 116 bytes.
The data spans offsets 112 through 114. A standard empty `TRAILER!!!`
record immediately afterwards ends at 240. Further calls return
`.Trailer(240)` even if the input continues.

## Acceptance rules

- Start at offset zero. Each header must contain `070701` and thirteen
  eight-digit ASCII hexadecimal fields, in either case. The check field
  must be zero. `070702` is unsupported.
- The declared name must include a final zero. By default that is the
  only zero. Set `extra_nuls: true` to allow the additional trailing zeros
  described in the [Linux initramfs format](https://docs.kernel.org/driver-api/early-userspace/buffer-format.html).
  The returned name excludes all terminators. A nonzero byte after the
  first terminator is invalid. Callers decide whether to accept empty,
  duplicate, absolute or relative names.
- Both the name and the payload must have enough zero padding to reach
  the next four-byte boundary. The reader checks lengths against the
  remaining slice before advancing.
- All five limits are inclusive. Zero allows no units of that kind.
  `name` and `data` bound each entry; `total_names` and `total_data`
  bound the sums of the declared lengths. Alignment bytes are excluded.
  The trailer consumes no entry or byte budget. Its usual 11-byte name
  is always allowed; an extended trailer name must fit `name`.
- This reader requires a trailer with zero data size. EOF at a record
  boundary without one returns `MissingTrailer`. An incomplete record
  returns `Truncated` unless a malformed field or limit fails first.
  The trailer offset includes its four-byte padding. The caller checks
  any suffix, block padding or subsequent archive independently.

The caller also owns decompression, file type policy and hard link handling.
Run `blood test`, `blood check` and `blood lint` in this directory.
