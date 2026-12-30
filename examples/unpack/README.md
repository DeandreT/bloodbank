# Publish a two-member gzip record

The [receiver](receiver/unpack.blood) accepts two gzip members containing
one sequence of hexadecimal digits. For example, `00a` followed by `Bff42`
produces the four bytes `00 ab ff 42`. Hematocrit reads up to seven
compressed bytes at a time. The receiver carries an unmatched digit across
chunks and members so Tetramer always gets complete pairs.

`receiver.publish(parent, wire)` needs an existing private directory with
stable names. It creates `draft` exclusively and writes provisional bytes
there. It checks both trailers, the member count and the final pair, then
closes the writer before asking Styptic to rename `draft` to `current`.
Readers already holding the old file keep their original bytes. A failed
decode leaves `current` alone and closes the draft for cleanup. An existing
`draft` blocks another import. Rename requires filesystem support for
atomic replacement; this example does not sync storage for crash recovery.

The input limit is 4 KiB. The decoder allows 32 blocks, 128 bytes per
header and 1,024 digits across both members, yielding at most 512 bytes.
The [tests](receiver/unpack_tests.blood) generate all inputs locally and use
simulated filesystems. They need no network or live filesystem provider.

## Stage an offline workspace

Use Blood 0.0.27. Copy `workspace.blood` and `receiver/` into an empty
directory. Add these sibling directories from the same checkout:

- `hematocrit/` from `libraries/hematocrit/`
- `tetramer/` from `libraries/tetramer/lib/`
- `styptic/` from `libraries/styptic/`, including its `os/` sources

Copy each `package.blood` and the production `.blood` files, preserving
subdirectories and omitting `*_tests.blood`. Remove the `toolchain` lines
from the copied Hematocrit and Styptic manifests; the workspace owns the
pin. Copy `libraries/hematocrit/blood-lint.json` to the workspace root.
The receiver and its Styptic dependency declare `Fs`, `Env` and `Random`.
An explicit parent avoids reading the environment. Hematocrit and Tetramer
require no capabilities. All dependencies are local workspace members.

From the staged workspace:

```sh
blood pkg lock
blood check --frozen
blood test --frozen --read-only-store --engine native receiver/unpack_tests.blood
```
