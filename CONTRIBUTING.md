# Contributing to bloodbank

Search existing issues first. If someone has already described the problem, add any new details there.

## Issue and pull request titles

Start with the affected library’s name in square brackets, then describe the problem or change. Give each library its own prefix for shared work. Use `[Bloodbank]` for repository-wide changes.

- `[Citrate] Clarify how to handle empty input`
- `[Cannula] [Intima] Document file descriptor ownership`
- `[Bloodbank] Update the contribution guide`

## Open an issue

Choose the affected library. For shared work, select `cross-package` and name each library. For repository-wide changes, select `repository-wide`.

- **Bug:** Include the library version or bloodbank commit, Blood compiler version, operating system, and architecture. Share the smallest example that reproduces the problem, what happened, and what you expected.
- **Feature:** Describe the task and show the behavior you want with a short input and output example. Open an issue before starting a broad API change.

Use synthetic data. Keep sensitive security details out of public issues and pull requests. Remove secrets, personal information, and private URLs from titles, descriptions, code, commit history, logs, screenshots, and attachments before sharing them.

## Work in the owning package

For a standalone package, start beside `package.blood`, for example in `libraries/efferent/`. For Tetramer’s `lib/` and `demo/`, use the workspace root at `libraries/tetramer/`.

Some checks need a temporary workspace. Start in `libraries/carmine/` for the [Carmine counter](libraries/carmine/README.md), `libraries/tunica/` for [Streamlab](libraries/tunica/streamlab/README.md), or `libraries/tunica/quic/` for the [QUIC checks](libraries/tunica/quic/README.md). Follow each guide to stage a separate workspace and run checks there. Remove the standalone toolchain pin only from the staged library copy.

Follow the [Blood authoring reference](https://github.com/anomalyco/blood/blob/v0.0.27/skills/blood/SKILL.md) and [guide](https://github.com/anomalyco/blood/blob/v0.0.27/docs/guide/README.md) for style and layout. Keep changes compatible with Blood 0.0.27. If `dev` guidance differs, verify the difference against that release before changing the compiler or a public API.

- Use `snake_case` for libraries and source files and `kebab-case` for apps and tools. Match the package name to its namespace and directory. Avoid repeating the namespace in names. Mark exported items and fields `pub` and hidden ones `priv`.
- Aliquot keeps sources beside its manifest; Efferent selects `src/`. Group three or more files with a common `x_` prefix in an `x/` folder and keep the parent namespace.
- Put `*_tests.blood` beside the code, as in `libraries/aliquot/cursor.blood` and `cursor_tests.blood`. If the manifest defines batches, put tests in the `Batch` named `tests` with marks `[.Test, .Leaf]`. Check that no earlier production batch claims them. Keep executable examples in separate workspace members.
- Give optional dependencies, native bindings or distinct capability requirements their own package when callers can opt in. For example, `crossmatch.provider` owns its C source and OpenSSL dependency. Use `test_caps` for extra test capabilities and `test_deps` for test-only dependencies. Explain any change to capabilities, FFI or callback permissions.
- Keep each project’s `package.lock` with its owning manifest. When dependencies or permissions change, run `blood pkg lock` there and review the resulting pins and grants. Keep `.blood/` caches out of commits.

From the owning package or workspace root, run `blood test` as you work. Finish with `blood check` and `blood lint`, and run `blood build` for affected binaries.

### Linux CI

[Blood CI](.github/workflows/blood.yml) checks the pull request merge commit on
GitHub-hosted Ubuntu. Owner-triggered pushes to this repository’s `main` run
the same library checks on a self-hosted Linux x86-64 runner. Each job verifies
the Blood release archive, fetches the packages pinned in each lock and runs
offline with a fresh store per library or workspace. A writable check
creates the snapshot. Subsequent checks, lint, tests and builds use
`--frozen --read-only-store` to keep both the dependencies and store fixed.

The [suite runner](.github/ci/check.py) checks, lints and runs native tests in
every library root. Efferent, Graft and Perfusion also run their deterministic
fixtures on the VM. [Paneo](libraries/paneo/README.md#explore-the-package)
runs tests tagged `vm` on the VM and the remaining tests natively.
The six [workflow libraries](README.md#workflows) run
their full suites on both engines. CI builds and runs the Tetramer demo, Porta and Serotype
catalogs, Perfusion completions, the Venogram scanner and Aliquot’s buffered
example with its README function. It also tests Antigen URNs, Perfusion
frame recovery, Intima publication, Serotype lighting and the
[Afferent and Capillary upload example](examples/upload/README.md).
Other standalone examples remain manual.

Run `forma.xml` from `libraries/forma/xml/` and `paneo.app` from
`libraries/paneo/app/`. CI runs the full native XML suite and the host's
display-free tests for lifecycle, navigation, storage and windowless sessions.
Run [GLX checks](libraries/paneo/app/glx/README.md#isolated-checks) separately
with the required development libraries and display variables unset.

Pull requests also test `crossmatch.provider` with Ubuntu’s OpenSSL development
headers. The main runner does not guarantee those headers. Both routes use
[Carmine’s display-free tests](libraries/carmine/README.md#platform-boundaries);
the desktop counter and native window tests require a working graphics backend
and a compatible linker. Run nested Carmine host packages separately with
their own platform dependencies, including Xvfb for X11 integration tests.
[Tunica’s optional providers](libraries/tunica/README.md)
and their integration fixtures require separate OpenSSL 4 or ngtcp2 setups.

## Open a pull request

Keep the [pull request](.github/pull_request_template.md) short and focused
on one change. Use `Fixes #N` when it resolves the issue or `Part of #N`
when work remains. Say what callers saw before, what they get now and why.
Mention nearby behavior you deliberately left alone. Submit unrelated
cleanup separately.

Name the affected libraries and targets. If callers need to change a call,
handle a new failure or grant a capability, show how. Explain what happens
to existing saved data or messages on the wire when a format changes.
Include a focused regression case for a bug fix. Update examples or
documentation when behavior changes.

Use a small synthetic example to show what you checked on the current
change. For a user-facing path, run the affected example or application
and describe the setup, action and observed result. Name the target and
relevant engine or provider. For example, a display-free Carmine test
exercises the model; say which desktop backend you used to verify a window.

For visible changes, attach current before-and-after screenshots from the
running UI directly to the PR. Record interactions when a still image
misses the behavior.
For performance claims, compare the same workload on the same target
before and after. Link longer evidence, and flag known problems and
anything you couldn't verify.

Check advisory findings against the current change and explain any
disagreement. Maintainers decide what needs to change.
