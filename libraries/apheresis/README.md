# Apheresis

Find the first eligible entry in a FIFO queue at a caller-supplied time.
`first_eligible` borrows an ordered slice and returns a zero-based index
or `.None`. An entry becomes eligible when `available_at <= now` and its
hold is absent or `held_until <= now`. Use one time scale throughout.

With Blood 0.0.26, run `blood test selection_tests.blood` in this package to try the print
queue example and the revalidation cases.

```blood
namespace apheresis

test "a print queue skips a held proof and a future edition" {
    let prints: Vec<Entry> = [
        Entry { id: 37, available_at: 4, held_until: .Some(58) },
        Entry { id: 12, available_at: 23 },
        Entry { id: 81, available_at: 46 },
    ]
    assert first_eligible(prints, 32) == .Some(1)
    prints[1].held_until = .Some(39)
    assert first_eligible(prints, 32).is_none()
}
```

The scan stops at the first match, even if a later entry became eligible
earlier. It uses constant extra space and performs no allocation, mutation,
sorting, clock reads or I/O. An indexed store can walk its records in FIFO
order and call `entry.is_eligible(now)` directly.

## Before claiming a candidate

Save the selected entry's `id` from the same snapshot. Use identities that
cannot be reused while a candidate is outstanding. Immediately before
attempting a lock, read the current record from the authoritative source
and check it with a fresh timestamp:

```blood
priv fn still_matches(expected_id: u64, current: Option<Entry>, now: u64) -> bool {
    let .Some(entry) = current else { return false }
    entry.id == expected_id && entry.is_eligible(now)
}
```

Discard a missing, replaced, postponed or newly held candidate. A match
only justifies attempting a claim. The caller must enforce identity and
eligibility atomically with the claim or recheck under the lock before
delivery. Apheresis never reserves an entry.
