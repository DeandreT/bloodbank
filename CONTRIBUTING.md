# Contributing to bloodbank

Search existing issues first. If someone has already described the problem, add any new details there.

## Open an issue

Choose the affected library. If the change spans libraries, select `cross-package` and name each one.

- **Bug:** Include the library version or bloodbank commit, Blood compiler version, operating system, and architecture. Share the smallest example that reproduces the problem, what happened, and what you expected.
- **Feature:** Describe the task and show the behavior you want with a short input and output example. Open an issue before starting a broad API change.

Use synthetic data. Keep sensitive security details out of public issues and pull requests. Remove secrets, personal information, and private URLs from titles, descriptions, code, commit history, logs, screenshots, and attachments before sharing them.

## Work in the owning package

Start in the directory with `package.blood` or the workspace that lists it. For example, run Efferent’s checks from `libraries/efferent/`. Tetramer’s `lib/` and `demo/` share the workspace in `libraries/tetramer/`.

- Follow [Blood’s directory conventions](https://github.com/anomalyco/blood/blob/f3fc22cb0beab5bef698feaf274a7d472deb61af/docs/style.md#2-packages-folders-and-visibility). Use `snake_case` for libraries and source files, and `kebab-case` for apps and tools. Aliquot keeps sources beside its manifest; Efferent selects `src/`. Group three or more files with a common `x_` prefix in an `x/` folder and keep the parent namespace.
- Put tests beside the code, as in `libraries/aliquot/cursor.blood` and `cursor_tests.blood`. If the manifest lists batches, exclude tests from production and include them in the `tests` batch with `[.Test, .Leaf]`. Keep executable examples in separate workspace members.
- Give optional dependencies, native bindings or distinct capability requirements their own package when callers can opt in. For example, `crossmatch.provider` owns its C source and OpenSSL dependency. Use `test_caps` for extra test capabilities and `test_deps` for test-only dependencies. Explain any change to capabilities, FFI or callback permissions.
- Keep each project’s `package.lock` with its owning manifest. When dependencies or permissions change, run `blood pkg lock` there and review the resulting pins and grants. Keep `.blood/` caches out of commits.

## Open a pull request

Keep each pull request focused on one change. Link the issue it addresses and explain how the change affects callers. Submit unrelated cleanup separately.

Include a focused regression case for a bug fix. Update examples or documentation when behavior changes. Tell reviewers what you checked, which target you used, and what remains unverified.
