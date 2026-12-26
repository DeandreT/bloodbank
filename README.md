# styptic

Temporary files, directories and seekable scratch buffers for Blood 0.0.23.
Every resource has a linear owner. Arrange cleanup with `defer` as soon as
you acquire it, or consume it explicitly to check cleanup errors.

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
