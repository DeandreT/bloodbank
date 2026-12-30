# Rouleaux

Rouleaux selects work in enqueue order while keeping each group in order
across retries and leases. It uses Blood 0.0.27, the standard library and
no host capabilities. Only the [lease model test](lease_model_tests.blood) uses `verify`.

## Let another group progress

Run `blood test` in this package to exercise the example in `order_tests.blood`.
Group 17 waits until tick 20. Group 42 can proceed during the wait and
while the first item in group 17 is leased.

```blood
namespace rouleaux

test "a retry holds only its group" {
    let first = Key { group: 17, item: 1 }
    let second = Key { group: 17, item: 2 }
    let other = Key { group: 42, item: 1 }
    let entries = [Entry { key: first, due: 20 }, Entry { key: second }, Entry { key: other }]
    assert select(entries, 19) == .Some(other)
    assert select(entries, 20) == .Some(first)

    let lease = Lease { owner: 8, generation: 3, expires: 30 }
    entries[0].lease = .Some(lease)
    assert select(entries, 21) == .Some(other)
    assert check_completion(entries, first, lease, 21) is .Allowed
    entries[0].done = true
    assert select(entries, 21) == .Some(second)
}
```

## Supply an ordered snapshot

Pass entries in enqueue order. Give each item a unique, stable `(group, item)`
key. Include every unfinished predecessor, even when it is waiting or leased.
Completed entries can stay in the slice or be omitted. Use one time scale for
`now`, `due` and `expires`.

`select(entries, now)` returns the first eligible key or `.None`. Only the
first unfinished entry of each group competes. It becomes eligible at
`now >= due` if it has no lease or `now >= expires`. Call again with a fresh
snapshot and time when either changes. Selection keeps a temporary set of
groups and leaves the entries untouched.

## Check before completing

Assign a fresh generation on every assignment, including reassignment to
the same owner. Never reuse a generation for that key. Keep the key and
lease from the assignment together.

Call `check_completion(entries, key, held, now)` on a fresh authoritative
snapshot. It returns `.NotHead` for a missing, completed or out-of-order
item, `.NotDue` for a waiting head, `.Unleased` for a missing lease,
`.Superseded` for an owner or generation mismatch, and `.Expired` at or
after the current expiry. The stored expiry controls readiness; `held`
supplies only the owner and generation.

Only `.Allowed` permits the caller to attempt completion. Commit each claim
or completion atomically against the snapshot you checked, including the
group head, readiness and current lease. If the comparison fails, reload
and recheck. Rouleaux performs no writes, starts no timers and reserves
no work.
