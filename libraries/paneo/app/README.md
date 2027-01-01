# Paneo App

Paneo App hosts one application model with a root view and an optional child
window. A creator restores the model, an update function handles typed events,
and a draw function declares
the view. The same model can run in a desktop window, on a browser surface,
or under an explicit clock in a test.

Use Blood 0.0.27 with the checked-in package lock. At runtime the portable
runner needs no display, OS window handle, or graphics device. On Linux,
check the [build environment](#platform-boundaries) before running these
portable tests from the package root:

```sh
blood test host_tests.blood navigation_tests.blood storage_tests.blood windowless_tests.blood --engine native
```

The separate native integration selection needs a working desktop UI
backend even for offscreen windows. Check the [platform limits](#platform-boundaries)
before running it:

```sh
blood test native_integration_tests.blood --engine native
```

## Consumer permissions

Use `paneo.app` at `libraries/paneo/app` with a revision containing that
manifest. Grant the host `Fs` and FFI access. Provide `std.sys.Fs` for
file-backed storage. In a windowless session you can use `Storage.new()`
and explicit timestamps.

Declare `ui` directly from `.Blood` with `caps: []`, `allow_ffi: true` and
`allow_callbacks: ["blood_ui_live_relayout_cb"]`. Only `ui` needs the callback.
For indirect UI dependencies, use these grants in the application manifest
or at the workspace root:

```blood
grants: [
    Grant { via: ["paneo.app", "ui.app"], source: .Blood, allow_ffi: true }
    Grant { via: ["paneo.app", "ui.web"], source: .Blood, allow_ffi: true }
]
```

For each direct import of `ui.app` or `ui.web`, give its dependency FFI
permission and omit the corresponding indirect grant. Review the consumer
lock after changing permissions.

## Platform boundaries

On Linux, native builds and tests compile the downloaded `ui` package's C
sources even when the application uses only `Windowless`. For portable
tests, use a minimal Linux build image without the optional desktop, text
and WebGPU development headers. `ui` selects its headless stubs at compile
time when its header checks fail. A missing display alone has no effect on
those checks.

The following header sets enable optional code independently:

- **Window system:** `wayland-client.h`, `xcb/xcb.h`, `xkbcommon/xkbcommon.h`
  and `xkbcommon/xkbcommon-keysyms.h`.
- **Text:** `fontconfig/fontconfig.h`, `ft2build.h`, `hb.h` and `hb-ft.h`.
- **WebGPU:** `webgpu/webgpu.h` and `webgpu/wgpu.h`.

On Linux ELF targets, a complete set enables code that uses
`UI_LINUX_DEP_LIB` to emit `.deplibs` records. Blood 0.0.27 disables GNU
inline assembly for downloaded C sources, so Clang rejects that macro
during compilation, before linking or opening a window. For a headless
build, check that each set lacks at least one header on the compiler's
include path.

The headless stubs support `Windowless` sessions. `run`, `run_file`,
`next`, `next_pair`, and native integration tests
require a working native UI backend. Even `Runner.open_headless` uses
native offscreen handles and needs a working wgpu backend. A failed
native open remains an error.

Explicit `.OpenGl` selection fails
with `.UnsupportedRenderer`. There is no direct graphics context, screenshot
API, arbitrary window hierarchy, automatic system-theme listener, native
raw-event filter, or widget-memory snapshot. The browser surface uses its
default shell theme; draw code can read the requested theme from the frame.
Only application settings and standard-window dimensions persist.
