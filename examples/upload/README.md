# Stream an HTTP/2 upload

The [relay application](relay/body_tests.blood) owns a streaming client
and server connected by two byte buffers. Afferent selects the route and
hands the application a captured file key. Each `Upload` owns a Capillary
receiver. The sender exhausts its window with the first chunk. Only after
the receiver accepts it does the application drain the count and release
capacity for that stream. It then sends the final chunk.

To run the native test in a separate workspace, copy `workspace.blood` and
`relay/` into an empty directory. Beside `relay/`, create `afferent/` and
`capillary/` from the corresponding `libraries/` directories, including
their manifests and top-level production Blood sources. Omit test files.
Remove `test_deps` from the copied Capillary manifest. Remove the toolchain
pins and Afferent's grants from the copied manifests because
`workspace.blood` supplies them. Put Afferent's `package.lock` at the
workspace root alongside Capillary's `blood-lint.json`. Fetch the locked
dependencies, check the workspace and
run `relay/body_tests.blood` with the native test engine.

In a standalone application, use the [Git dependency guide](../../README.md#add-a-dependency)
to pin `libraries/afferent` and `libraries/capillary` to commit
`ac371c8aedd11c5568ceef050015335db9e9641e`. Keep `http` as a direct Blood dependency and
follow [Afferent's grant guidance](../../libraries/afferent/README.md).
Capillary requires no permissions.
