# Experimental Linux GLX display

`carmine.glx` owns one X11 connection, a parent drawable and an optional
child. Each drawable gets a separate double-buffered GLX compatibility
context. The package uses Linux x86-64, Xlib, desktop OpenGL, Cairo and a
system sans font. Its C11 service requires the development headers and
link libraries for `X11`, `X11-xcb`, `xcb`, `GL`, `cairo` and `m`. The provider has no UI
package dependency.

The [X11 adapter](../x11/package.blood), `carmine.x11`,
connects this display to a
`carmine.Windowless<S, M>`. Implement `carmine.App<M>` and
`carmine.ChildView<M>` on `S`. Use `.Headless` and `.Automatic` for the
logical host. Select GLX by opening the display explicitly. The root
desktop runner's renderer options do not select this provider.
Both windows are top-level X windows. The child belongs to the application
model; it is not an X subwindow. Neither package implements `ui.WindowHost`.
The [provider](LICENSE) and [adapter](../x11/LICENSE) use the MIT license.
The system libraries and fonts remain separate dependencies.

## Standalone Git application

Start in a new directory outside any workspace. Use Blood 0.0.27 and
this `package.blood`. The core and GLX revisions match the adapter's pins.

```blood
Package {
    name: "lantern"
    toolchain: "0.0.27"
    src: "."
    caps: [.Fs]
    deps: [
        Dep {
            name: "carmine.x11"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "6fd92b279343946a54252051cee0d929303dc2d4"
                path: "libraries/carmine/x11"
            }
            caps: [.Fs]
            allow_ffi: true
        }
        Dep {
            name: "carmine"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "83a98b7b88bad654423f62cd0312558a2e038f7c"
                path: "libraries/carmine"
            }
            caps: [.Fs]
            allow_ffi: true
        }
        Dep {
            name: "carmine.glx"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "83a98b7b88bad654423f62cd0312558a2e038f7c"
                path: "libraries/carmine/glx"
            }
            caps: []
            allow_ffi: true
        }
        Dep {
            name: "ui"
            source: .Blood
            caps: []
            allow_ffi: true
            allow_callbacks: ["blood_ui_live_relayout_cb"]
        }
        Dep { name: "ui.app", source: .Blood, caps: [], allow_ffi: true }
        Dep { name: "ui.web", source: .Blood, caps: [], allow_ffi: true }
    ]
}
```

The application grants `.Fs` through the adapter to Carmine even when
storage stays in memory. Only file persistence needs a runtime filesystem
provider. The application directly authorizes the three UI dependencies,
including `ui.web` for Carmine's web integration. Only `ui` receives the
relayout callback. Do not add transitive grants for these direct dependencies.

Add your `lantern.main` and model using [Embedding](#embedding). Keep
the application's own lock. This route uses the downloaded packages
unchanged. On first use, initialize the source store with `blood check`
before checking the accepted snapshot with `--frozen`:

```sh
blood pkg lock
blood pkg fetch           # if locked packages are missing locally
blood pkg fetch --frozen  # validate the cached packages against the lock
blood check
blood check --frozen --read-only-store
blood build lantern.main --frozen --read-only-store -o ./lantern
```

Use a minimal Linux x86-64 build image with the GLX dependencies above.
Keep `xcb/xcb.h` and `cairo/cairo.h` available. Leave `wayland-client.h`,
`hb-ft.h` and `webgpu/wgpu.h` off the compiler's include path. Each absence
breaks a different optional [UI header group](../README.md#platform-boundaries).
For example, omit the Wayland, HarfBuzz and WebGPU development packages;
runtime libraries can stay installed. Check the effective include paths,
including transitive development dependencies. The UI stubs handle the
logical scenes; the separate GLX provider paints the windows.

## Source workspace

Use Blood 0.0.27. Start with a new workspace outside the checkout and put
the toolchain pin in `workspace.blood`. Copy the six core production files
listed in the shell example below into `carmine/`, `display.blood` and
`surface.c` into `glx/`, and `adapter.blood` into `x11/`. Include each
package's manifest and license. Remove the standalone toolchain lines only
from the workspace copies. In the `x11` copy also remove both `source: .Git`
blocks so `carmine` and `carmine.glx` resolve by member name. Keep the
dependency names, capabilities and FFI permissions. Put your executable
in `app/`.

For a local UI source build without the Linux desktop shell, use the
official Blood v0.0.27 source at `635fdfc3b31d20361847ba01d5da6d3fd8193937`.
Local members are trusted source. Use a separate copy and keep the original
manifests and lock intact.

```blood
Workspace {
    toolchain: "0.0.27"
    members: [
        "pkg/abi", "pkg/ui", "pkg/ui/app", "pkg/ui/tokens",
        "pkg/ui/authority", "pkg/ui/doc", "pkg/ui/render_plan",
        "pkg/ui/handoff", "pkg/ui/web", "carmine", "glx", "x11", "app"
    ]
}
```

1. Copy the listed `pkg/` packages at their original paths, with production
   Blood files, manifests and applicable notices. Include subdirectories
   belonging to each package. Skip other nested packages, examples, tests,
   benchmarks and fixtures.
2. In those copies omit test batches, their `*_tests.blood` exclusions and
   `test_deps`. In `pkg/ui/package.blood` omit the `linux: Link` block
   for the unused desktop shell. Keep the UI symbol declarations. Leave
   the provider's `surface.c` link intact.
3. In the `carmine` and `x11` copies resolve UI dependencies by member name:
   omit `source: .Blood` and the external-only `allow_callbacks` field.
   Keep the `allow_ffi` and filesystem permissions. Use the same local
   convention in `app/package.blood`, for example:

```blood
deps: [
    Dep { name: "carmine", caps: [.Fs], allow_ffi: true }
    Dep { name: "carmine.glx", allow_ffi: true }
    Dep { name: "carmine.x11", caps: [.Fs], allow_ffi: true }
    Dep { name: "ui", allow_ffi: true }
    Dep { name: "ui.app", allow_ffi: true }
]
```

From the workspace root, run `blood check` and `blood build app.main -o ./demo`
for an application named `app`. This route supports the windowless pump;
it cannot supply the stock Linux desktop shell. With external `.Blood`
dependencies instead, retain their original callback permissions and
use the consumer's own lock. That route depends on the external UI link
constraints described in the [core guide](../README.md#platform-boundaries).

## Embedding

For either installation, provide `carmine.glx.Native` in
the entry point. Open the display before calling the application creator
so an unavailable backend cannot start the model.

```blood
provide { carmine.glx.Native } {
    let d = carmine.glx.Display.open(320, 180, .AssignedXvfb)?
    defer d.close()
    let h = carmine.start<Model, u64>(options(), carmine.Storage.new(), 10, create)?
    let r = carmine.Windowless.open(move h)?
    defer r.host.finish()
    let capture = carmine.x11.pump(mut d, mut r, 10)?
    if capture is .Some(frame) {
        assert frame.parent.rgba.len() == frame.parent.width * frame.parent.height * 4
    }
}
```

The [adapter tests](../x11/xvfb_tests.blood) define `Model`,
`options` and `create`. `.Environment` uses the application's `DISPLAY`;
tests use `.AssignedXvfb` only. Keep the linear display on its opening OS
thread, with no other current GL context, and close it on every exit. Opening returns
`NoDisplay`, `NoContext`, `Busy` or `UnassignedDisplay` on refusal.

**Process requirements:** run the isolated checks serially. Use a single
Xlib thread across the entire process, including other libraries. Concurrent
Xlib callers require the embedding application to call `XInitThreads`
successfully before the process's first Xlib call. The provider cannot do
this retroactively. Never share a display owner between threads.

Xlib retains the event queue. Focus requests use checked XCB calls on
the same connection, so a window that becomes unmapped returns `Window`.
The provider never replaces the process error handler. Other Xlib and
GLX protocol errors follow the embedding application's error policy;
the default handler can terminate the process. General desktop use remains
experimental. Use an isolated process and keep the server and owned
windows alive throughout the session.

Match the initial drawable to the host's size, including persisted geometry.
Use `d.request(.Parent, .Resize { width, height })?` to change it. Call
`pump` with nondecreasing nanoseconds on each event-loop turn and at the
host's next deadline. It handles up to 64 events, reconciles the child,
and renders both visible surfaces. Keep one host paired with its display.
A hidden child retains its drawable. Replacing or disposing the child
retires that drawable before routing any more queued events to the new scene.
A close request goes to the application
before any drawable is released. `.None` ends the loop after save and exit;
on a provider failure call `r.host.finish()` as well. `finish` is idempotent.
Flush `r.host.frame.storage` to your application's settings path when
`r.host.frame.saves` changes, including on the final turn. The pump doesn't
write files. Use `show_child_saved` with the same key to restore a child.
Let the pump manage the display's child slot; don't mix in manual slot
changes or attach a second host.

Each `Image` owns a tightly packed top-down RGBA8 readback of the GL back
buffer immediately before swap. It does not verify what appears on the
display after swap. In assigned mode only, `d.swapped(.Child)?` checks the
owned window's RGB pixels after presentation and returns its X window ID
and swap count. Use an unobscured 24-bit TrueColor server with RGB masks
`0xff0000`, `0xff00`, `0xff`. The check makes that context current; call it
between completed frames. For both fills and text, a clip of `(0, 0, 0, 0)`
uses the drawable size measured at `begin`. Other clips must have finite
coordinates and positive finite dimensions. An explicit empty clip
`(-1, -1, 0, 0)` hides the entire primitive.

Keep both windows fully visible: obscured
pixels in a window framebuffer are undefined. The child starts eight pixels
to the right of the parent. Assigned mode rejects overlapping, unmapped or
off-screen drawables before rendering. The adapter borrows the committed quads,
text runs and UTF-8 bytes only for painting. It draws flat clipped rectangles
with GL scissoring and composites Cairo's default sans glyphs with premultiplied
alpha. Counted text containing a NUL byte fails with `Paint`. Layout uses
fixed `OutlineText` metrics. Pixel values depend on installed
fonts and the GL implementation. The maximum surface is 8192 per axis and
16,777,216 pixels total. Coordinates are one logical point per pixel.

Input covers primary pointer movement and clicks, F1–F12, focus changes,
resize, exposure and WM delete. Losing focus cancels pointer capture; the
host remembers its last focused pane. The adapter does not implement a full
theme renderer, text shaping or editing, modifiers, images, transforms,
arbitrary canvas strokes, fractional scaling, Wayland, GPU selection, or
recovery after a live X server disconnect. It uses fixed native window titles.

## Isolated checks

The negative selection requires no UI dependency and no display. From the
`glx/` directory inside the Carmine package, run:

```sh
env -u DISPLAY -u WAYLAND_DISPLAY -u CARMINE_XVFB blood test no_display_tests.blood --engine native
```

For the graphics cases, use only a separately assigned Xvfb display
with GLX, software Mesa, a 24-bit screen of at least 640 × 480, no
window manager and no other clients. Set
`CARMINE_XVFB` to its assigned local display number including `:`.
The guard checks the exact name and software setting before XOpenDisplay;
each context must also report `llvmpipe` or `softpipe` via `GL_RENDERER`.
The caller is responsible for verifying the server is Xvfb. Never derive
the assignment from the current desktop environment.

Start in the Carmine package directory (`libraries/carmine` in a multi-library
checkout), one level above `glx/` and `x11/`. Stage an isolated workspace.
Move the standalone toolchain pins to the workspace in these temporary
copies only.
The adapter resolves `carmine` and `carmine.glx` by member name.
For the local source workspace above, include `x11/xvfb_tests.blood`
in the adapter package and run the final test loop there with the
isolated display variables set. The following separate recipe uses
external UI packages and requires a working external UI link.

Run one case per invocation. Each case maps its parent at the same
screen coordinates, and `swapped` reads the visible X drawable. Even
separate processes share focus and can obscure each other's windows.
The `-k` filter matches text. Each full title below selects one case
in this file; `--list` shows the inventory.

```sh
(
set -eu
: "${CARMINE_XVFB:?assign an isolated Xvfb display}"
work=$(mktemp -d)
mkdir "$work/carmine" "$work/glx" "$work/x11"
cp child.blood desktop.blood host.blood storage.blood web.blood windowless.blood "$work/carmine/"
sed '/^[[:space:]]*toolchain:/d' package.blood > "$work/carmine/package.blood"
cp glx/display.blood glx/surface.c "$work/glx/"
sed '/^[[:space:]]*toolchain:/d' glx/package.blood > "$work/glx/package.blood"
cp x11/adapter.blood x11/xvfb_tests.blood "$work/x11/"
sed -e '/^[[:space:]]*toolchain:/d' \
    -e '/^[[:space:]]*source: \.Git {/,/^[[:space:]]*}$/d' \
    x11/package.blood > "$work/x11/package.blood"
echo 'Workspace { toolchain: "0.0.27", members: ["carmine", "glx", "x11"] }' > "$work/workspace.blood"
cd "$work"
blood pkg lock
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR XDG_SESSION_TYPE DBUS_SESSION_BUS_ADDRESS
export DISPLAY="$CARMINE_XVFB" LIBGL_ALWAYS_SOFTWARE=1
blood test x11/xvfb_tests.blood --list
for title in \
    'Xvfb projects both scenes and routes X events through one persistent model' \
    'Xvfb releases GLX ownership on failed initialization and explicit close' \
    'Xvfb clips fills and glyphs to the resized back buffer' \
    'Xvfb replaces the child drawable before routing queued events and verifies swaps' \
    'Xvfb drops child close and key events retired inside their delivery turn'
do
    blood test x11/xvfb_tests.blood --engine native -k "$title"
done
)
```

These checks exercise this provider only. The root desktop integration
selection still requires a working official native shell.
