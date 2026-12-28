# styptic

Temporary files, directories and seekable scratch buffers for Blood 0.0.23.
Every resource has a linear owner. Arrange cleanup with `defer` as soon as
you acquire it, or consume it explicitly to check cleanup errors.

Use this standalone `package.blood` even when you pass an explicit parent:

```blood
Package {
    name: "reports"
    toolchain: "0.0.23"
    src: "."
    caps: [.Env, .Fs, .Random]
    deps: [
        Dep {
            name: "styptic"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "48a9859ac1d3a4a259ac824f7308f42b5fb95236"
                path: "libraries/styptic"
            }
            caps: [.Env, .Fs, .Random]
        }
    ]
}
```

Keep `.Env` in both lists for the default-directory functions. At runtime
the `named_in` example below needs only `std.sys.Fs` and `std.sys.Random`.

Run `blood test --engine native os/retry_tests.blood` from `libraries/styptic/`
on Linux or macOS to exercise a two-name publication budget with non-UTF-8 paths.

## Write a report

```blood
pub fn publish(parent: str, dest: str)
    needs { std.sys.Fs, std.sys.Random } fails { std.sys.IoError } {
    let names = styptic.Options { prefix: "report-", suffix: ".txt" }
    let draft = names.named_in(parent)?
    defer { let _ = styptic.File.close_quiet(move draft) }
    draft.write_all("total: 42\n")?
    draft.persist(dest)?
}
```

`persist` atomically replaces the destination by rename. Choose a parent
on the destination filesystem. A failed publication, including a cross-device
error, keeps the original owner usable for retry. Success updates `path()`
and disarms removal; the descriptor remains open until closed. A second
publication through the same owner fails. Publication does not flush storage:
`File.sync` can flush the file before publication, and crash durability may
also require syncing its parent directory.

For **create only**, use `draft.persist_new(dest)?`. The filesystem creates
the destination as a hard link in one exclusive operation. An existing
destination yields `IoError` with kind `Exists`. A filesystem without hard
links can refuse publication. After linking, removing the source is a
separate operation:

- `None` means only the published name remains.
- `Some(error)` means publication succeeded and source removal failed.
  `path()` still names the source. Both `persist` and `persist_new` now
  reject a second publication with `Invalid`. Close retries only the source
  removal, even with `cleanup: false`. `keep` transfers responsibility for
  that name to the caller. A process exit between operations can leave both names.

## POSIX names with arbitrary bytes

`Options.named_in_os(parent)` accepts a `std.path.OsPath` and uses the
configured text affixes. `named_with_os` takes explicit byte prefix and
suffix paths in their place. Both return a linear `OsEntry` and an owned
descriptor. Close each independently. The descriptor follows `file_mode`
and `append`; `cleanup` controls removal of an unpublished name.

```blood
pub fn save_bytes(parent: std.path.OsPath, dest: std.path.OsPath)
    needs { std.sys.Fs, std.sys.Random } fails { std.sys.IoError } {
    let options = styptic.Options {}
    let suffix: Vec<u8> = [0xfe]
    let (entry, fd) = options.named_with_os(parent,
        std.path.OsPath.from_str("part-"), std.path.OsPath.from_bytes(suffix))?
    defer std.sys.Fs.close_quiet(move fd)
    defer { let _ = styptic.OsEntry.close_quiet(move entry) }
    std.sys.Fs.write_all(fd, "record")?
    entry.persist_os(dest)?
}
```

The assembled leaf cannot be empty, `.` or `..`, or contain `/` or NUL.
`entry.path()` returns the exact bytes as an owned path. Only diagnostic
labels use display text. Arbitrary bytes require a POSIX filesystem that
accepts those names.

`persist_os` replaces by rename. Passing the exact current path publishes
it in place. A different spelling that already names the same file, including
a hard link, fails with `Exists`. The owner still tracks the original name
for retry or cleanup. `OsEntry.keep` transfers that responsibility to you.

Use private directories and keep the working directory, ancestors and both
names stable during each operation. Identity checks and filesystem mutations
are separate calls. Keep the descriptor open through publication or cleanup
to prevent reuse of its file ID. If creation cannot establish an ID, it
closes the descriptor and reports the path without removing an unverified name.

For create-only publication, call `entry.persist_new_os(dest)?`. An
exclusive hard link commits the destination. `Exists` leaves both files
intact and allows retry. `None` means the original name is gone. With
`Some(error)` the destination is live and close retries only source cleanup,
even with `cleanup: false`. Keep the descriptor open until then.

### Temporary directories with byte names

`options.directory_with_os(parent, prefix, suffix)` accepts three `OsPath`
values and uses `dir_mode`. `dir.path()` copies the exact path and
`OsDirectory.keep(move dir)` transfers the whole tree to you.

For recursive cleanup, use `OsDirectory.close(move dir, slot)?` with a
fresh UTF-8 path outside the tree in a private directory on the same
filesystem. Close reserves that path as an empty directory with mode 0700,
moves the owned tree onto it, checks its identity and removes it recursively.
An occupied slot fails without changing either name. Keep both paths and
ancestors stable throughout. Close consumes the owner even on error: save
`dir.path()` first and check the original and slot on failure. A failure
after the move can leave a partial tree at the slot. With `cleanup: false`
close leaves the tree in place. `close_quiet` returns any error as data.

## Scope a workspace

```blood
pub fn workspace() fails { std.sys.IoError } {
    provide { std.sys.SystemEnv, std.sys.SystemFs, std.sys.Random.Live } {
        let names = styptic.Options {}
        let dir = names.directory()?
        defer { let _ = styptic.Directory.close_quiet(move dir) }
        let fd = names.anonymous_in(dir.path())?
        defer std.sys.Fs.close_quiet(move fd)
        std.sys.Fs.write_all(fd, "intermediate")?
    }
}
```

`directory`, `named` and `anonymous` read the platform temporary root
through `std.sys.Env`. Each `_in(parent)` form needs only `std.sys.Fs`
and `std.sys.Random`. The parent must exist. Use a private, trusted parent
that stays in place throughout the operation. Names combine `.tmp`, six
random characters and an empty suffix by default. Set `random_chars` from
0 to 255; zero requests exactly one attempt at the fixed name. Randomized
creation retries only collisions, up to 128 attempts. The complete name
must be a single component without NUL, slash, backslash or colon.
`file_mode` and `dir_mode` default to decimal 384 and 448 (0600 and 0700
before the process mask). Host ACLs and filesystem rules still apply.

Set `cleanup: false` to retain unpublished named files and directories when
their owners close. The file descriptor still closes. Save `path()` before
closing if you need the name afterward. `anonymous_in` and `File.into_fd`
always attempt to unlink a temporary name.

```blood
pub fn journal(parent: str) -> str
    needs { std.sys.Fs, std.sys.Random } fails { std.sys.IoError } {
    let options = styptic.Options { prefix: "events-", append: true }
    let file = options.named_in(parent)?
    {
        errdefer { let _ = styptic.File.close_quiet(move file) }
        file.write_all("started\n")?
        file.write_all("finished\n")?
    }
    let (path, fd) = styptic.File.keep(move file)
    std.sys.Fs.close(move fd)?
    path
}
```

`append: true` gives the named file a **write-only append descriptor**.
`keep`, `into_parts` and `into_fd` transfer that same descriptor. Each
sequential write goes to the current end of the file, even after a seek.
`Fs.write_at` rejects append descriptors. Ordinary files retain positional
read/write access. Calling `append_all` on an ordinary file uses a separate
writer and leaves its primary offset alone.

Creation reserves the name exclusively with `file_mode`, opens an append
writer while the reservation is live and checks that both descriptors refer
to the same file. The filesystem must permit reopening for writing. If setup
fails, the owner closes its handles and attempts to remove the original
entry even with `cleanup: false`. Use a stable private parent. The append
open can create a name if another process removes it during setup.

`File.write_all` checks the tracked name before appending. For append files,
`read_exact_at` opens a checked reader and needs a readable name. `reopen`
still returns an independent read/write descriptor. Anonymous creation
rejects `append: true`.

For a native caller already authorized to use `std.os.Libc`, this example
shows the offset behavior on a newly created file. Supply a private parent
and the host filesystem. With `append` enabled the result is `"AB"`; with
it disabled the result is `"B"`.

```blood
pub fn write_after_seek(parent: str, append: bool) -> str
    needs { std.sys.Fs, std.sys.Random, std.os.Libc }
    fails { std.sys.IoError, std.os.Errno, std.Malformed } {
    let options = styptic.Options { append }
    let file = options.named_in(parent)?
    {
        errdefer { let _ = styptic.File.close_quiet(move file) }
        file.write_all("A")?
    }
    let (path, fd) = styptic.File.into_parts(move file)
    defer { let _ = styptic.Path.close_quiet(move path) }
    defer std.sys.Fs.close_quiet(move fd)
    let _ = fd.lseek(0, std.os.SEEK_SET)?
    std.sys.Fs.write_all(fd, "B")?
    std.sys.Fs.read_text(path.path())?
}
```

`Directory.close` removes descendants, including links without following
them. `Directory.keep` returns the path and transfers cleanup to the caller.
`File.keep` returns the path and an owned descriptor. `File.into_parts`
returns a linear `Path` plus an owned descriptor, so you can close the
descriptor before calling `persist`, `persist_new`, `keep` or `close` on
the path. `File.into_fd` unlinks a temporary name and transfers the handle;
a published name survives. `File.reopen` obtains an independent offset
and verifies the opened file identity.

`close` propagates failures such as denied removal or open-handle
restrictions. `close_quiet` consumes the same owner and returns
`Option<std.sys.IoError>`: `None` on success or `Some(error)` on failure.
Use `let _ =` when cleanup is best effort. To retain a secondary error
while an operation propagates its own failure, capture the deferred result:

```blood
pub fn stage(parent: str, mut cleanup: Option<std.sys.IoError>)
    needs { std.sys.Fs, std.sys.Random } fails { std.sys.IoError } {
    cleanup = .None
    let names = styptic.Options {}
    let file = names.named_in(parent)?
    defer { cleanup = styptic.File.close_quiet(move file) }
    file.write_all("scratch")?
}
```

Cleanup checks file identity, but another process can change a path between operations.
Use a provider with stable file IDs. Avoid directories subject to outside
cleanup while working by name. A trap or abrupt termination skips deferred
cleanup. Anonymous creation briefly has a name; once unlinked, its storage
lives until the last open handle closes. Hosts that forbid unlinking an
open file can reject this operation.

## Bound memory use

```blood
pub fn collect(parent: str) -> std.bytes.Bytes
    needs { std.sys.Fs, std.sys.Random } fails { std.sys.IoError } {
    let data = styptic.Spool.new_in(parent, 4)
    defer { let _ = styptic.Spool.close_quiet(move data) }
    data.write_all("abc")?
    data.write_all("def")?
    data.seek(1)?
    let out = std.bytes.Bytes.new()
    let _ = data.read(3, mut out)?
    out
}
```

`Spool.new(limit)` selects the environment root. `new_in` saves the supplied
parent until rollover; use an absolute path if the working directory might
change. The first write or `set_len` beyond the limit rolls to an anonymous
file. `roll()` forces this transition. A failed roll preserves memory and
cursor position. `read` appends to the output buffer, `seek` uses an
absolute byte offset, and truncation leaves the cursor unchanged.

`seek_relative(delta)` and `seek_end(delta)` accept signed byte offsets.
A position before zero or above `std.sys.MAX_FILE_LEN` fails with `Invalid`
and leaves the cursor unchanged. `append_all` writes at EOF regardless of
the cursor, restoring the prior position if the write fails.

`Spool.into_storage` consumes the spool without copying its contents.
`Memory` owns the bytes and `Disk` transfers an anonymous descriptor that
the caller must close. Both carry the logical position. Disk I/O uses
positional operations, so pass `position` explicitly to `read_at` or `write_at`.

```blood
pub fn length(move spool: styptic.Spool) -> u64
    needs { std.sys.Fs } fails { std.sys.IoError } {
    let storage = styptic.Spool.into_storage(move spool)
    match move storage {
        .Memory { bytes, .. } => bytes.len(),
        .Disk { fd, .. } => {
            defer std.sys.Fs.close_quiet(move fd)
            std.sys.Fs.size(fd)?
        },
    }
}
```
