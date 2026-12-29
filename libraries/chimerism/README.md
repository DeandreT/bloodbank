# Chimerism

Find every prefix length `k` that explains an observed byte sequence as
`replacement[..k]` followed by `original[k..]`. The result includes both
endpoints. Where the two inputs agree, the bytes cannot reveal which side
of the cut supplied them.

Run this example with `blood test cuts_tests.blood` using Blood 0.0.26:

```blood
namespace chimerism

test "a shared byte leaves two possible cuts" {
    let bounds = cuts("pond", "pine", "pind")?
    assert bounds.first == 2 && bounds.last == 3

    let scan = Scan.new()
    scan.push("po", "pi", "pi")?
    scan.push("nd", "ne", "nd")?
    assert scan.cuts() == bounds
}
```

`scan.push(original, replacement, seen)` accepts equal-length chunks at
the same offset. The caller supplies the bytes and decides when all three
inputs have ended. `scan.cuts()` describes the accepted prefix so far.
Empty chunks have no effect. Empty input has one valid cut, zero.

`LengthMismatch` and `LengthOverflow` reject uneven chunks and totals
beyond `u64`. `UnexpectedByte` means neither input matches at `at`;
`OutOfOrder` means a replacement-only byte followed an original-only byte.
Offsets are absolute and zero-based. A failed push leaves the scan unchanged.

Both paths take linear time and constant extra space. No input is retained.
