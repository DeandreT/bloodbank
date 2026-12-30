# Carmine

Carmine hosts one application model with a root view and an optional child
window. A creator restores the model, an update function handles typed events,
and a draw function declares
the view. The same model can run in a desktop window, on a browser surface,
or under an explicit clock in a test.

Use Blood 0.0.27 with the checked-in package lock. At runtime the portable
runner needs no display, OS window handle, or graphics device. On Linux,
check the [build environment](#platform-boundaries) before running these
portable tests from the package root:

```sh
blood test host_tests.blood storage_tests.blood windowless_tests.blood --engine native
```

The separate native integration selection needs a working desktop UI
backend even for offscreen windows. Check the [platform limits](#platform-boundaries)
before running it:

```sh
blood test native_integration_tests.blood --engine native
```

## Consumer permissions

This standalone `package.blood` uses `carmine` and the official `ui` package
as direct dependencies. Only `ui` receives callback permission.

```blood
Package {
    name: "desk"
    toolchain: "0.0.27"
    src: "."
    caps: [.Fs]
    deps: [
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
            name: "ui"
            source: .Blood
            caps: []
            allow_ffi: true
            allow_callbacks: ["blood_ui_live_relayout_cb"]
        }
    ]
    grants: [
        Grant { via: ["carmine", "ui.app"], source: .Blood, allow_ffi: true }
        Grant { via: ["carmine", "ui.web"], source: .Blood, allow_ffi: true }
    ]
}
```

Provide `std.sys.Fs` for file-backed storage. In a workspace, put `grants`
in `workspace.blood`.
For each directly imported `ui.app` or `ui.web`, put `allow_ffi: true`
on its dependency and omit its indirect grant. Refresh the consumer lock
after changing permissions. A headless application can use `Storage.new()`
and explicit timestamps without opening a file or display.

## Run the desktop counter

The [counter](examples/counter.blood) is a separate executable package.
Its [manifest](examples/package.blood) resolves `carmine` by workspace
member name. On a supported desktop, run the following commands from
`libraries/carmine/`. They create a temporary workspace with the library
and counter as siblings. The workspace owns the toolchain pin, so the
library copy omits that one line. The original manifest and lock
stay in place.

```sh
(
set -e
work=$(mktemp -d)
mkdir "$work/carmine" "$work/counter"
cp child.blood desktop.blood host.blood storage.blood web.blood windowless.blood "$work/carmine/"
sed '/^[[:space:]]*toolchain:/d' package.blood > "$work/carmine/package.blood"
cp examples/package.blood examples/counter.blood "$work/counter/"
echo 'Workspace { toolchain: "0.0.27", members: ["carmine", "counter"] }' > "$work/workspace.blood"
cd "$work"
blood pkg lock
blood run carmine.counter.main
)
```

The counter keeps its snapshot in memory and provides only `ui.WindowHost`.
Its manifest already grants filesystem access. The file-backed variant
below also needs a `std.sys.Fs` provider at runtime.

## Lifecycle

Implement `carmine.App<M>` on the application model `S`. The host owns
the model and frame. `update` can mutate both; copy any borrowed message
data you need to keep. `draw` reads the model and builds the view.
Wrap widget actions in `Event.Message`. `Event<M>` copies when `M` implements
`std.Copy`; messages with owned strings retain their ownership semantics.
Keep draw repeatable: the toolkit
can declare the view again for layout without delivering a new message.

`start` checks the renderer and viewport, applies saved standard-window
dimensions, then invokes the creator once. Return `.Err(.Initialization(reason))`
to stop before opening a window. The creator can read `Frame.storage`,
`Frame.options.platform`, `Frame.options.viewport.theme` and `Frame.window`.
`Frame.updates` counts delivered updates, excluding save and exit.

For example, using the counter model and its creator:

```blood
let opts = carmine.Options {
    title: "Counter"
    platform: .Headless
    save_interval_ns: 0
}
let h = carmine.start<Counter, Action>(move opts, carmine.Storage.new(), 0, create)?
assert h.tick(0)
assert h.dispatch(4, .Message(.Add))
h.frame.request_repaint(10)
assert !h.tick(13)
assert h.tick(14)
h.finish()
assert h.frame.storage.value<u64>("count")? == 1
```

Supply monotonic nanoseconds. `request_repaint()` schedules the next turn;
the earliest outstanding request wins. `deadline()` includes periodic saves.
`tick` delivers at most one due repaint and clamps backward time. A true
return from `tick` or `dispatch` asks the embedding loop to invalidate its
view. `Wake` is the timer message. `Window` carries size, scale and focus;
`Theme` updates the current preference. Send these events from platform
callbacks when supplying your own integration.

Handle `Close` with `f.cancel_close()` to veto it. Call `f.close()` in a
message handler to confirm an exit. `finish()` always shuts down and is safe
to repeat. With persistence enabled, the final `Save` precedes `Exit`.
Treat both as lifecycle notifications; change stored values in `Save`.

## Windowless sessions

Create a `.Headless` host and pass it to `Windowless.open`. Each logical
window gets its own `ui.Session` with fixed `ui.OutlineText` metrics and a
`ui.FakeShell` that records presentations. `Scene.input` routes `ui.Input`
to controls and `Scene.step` lays out and presents each visible view.
The session ID selects the painter independently of keyboard focus. Both
painters read one application model. No OS event queue is involved.
Implement `carmine.ChildView<M>` alongside `carmine.App<M>` on the model,
even if the first turn has no child. `Windowless.open` takes only the host.
Move any child painter previously passed to `open` into `draw_child`, or
call it directly there. The child view runs only while visible. Its widgets
must own any data retained after the call.

For the counter, reuse the [details view below](#embed-a-child-window):

```blood
impl carmine.ChildView<Action> for Counter {
    fn draw_child(model: Counter, f: carmine.Frame, mut v: ui.View<carmine.Event<Action>>) {
        details(model, f, mut v)
    }
}
```

Then drive the host with an explicit clock:

```blood
let opts = carmine.Options { title: "Counter", platform: .Headless }
let h = carmine.start<Counter, Action>(move opts, carmine.Storage.new(), 0, create)?
let r = carmine.Windowless.open(move h)?
let _ = r.step(0, .Tick)
let _ = r.host.frame.child.show("Details", 320.0, 180.0)
let _ = r.step(1, .Focus(.Child))
let _ = r.step(2, .Input(.Key { key: .Tab }))
let _ = r.step(3, .Close(.Child))
r.host.frame.request_repaint(5)
let _ = r.step(8, .Tick)
let _ = r.step(9, .Close(.Parent))
```

Start with a tick to declare widgets before delivering input. `step` takes
monotonic nanoseconds and returns false once the application shuts down.
Use `Turn.Tick` for time; each turn advances the visible scenes from its
timestamp. Send `Turn.Focus` to switch logical windows. A hidden child
retains its scene and yields focus to the parent. A close can be vetoed;
an accepted child close drops only that scene. `output(id)` reports
presentation counts, and `declaration(id)` returns decoded declaration
bytes for inspection. These outputs contain no raster image.

Use `r.resize(id, width, height)` to resize a pane without moving focus.
For a queued child event, capture `r.child_session()` when receiving it and
pass `.Some(session)` to `r.step_from(now, turn, .Some(session))`. The host
advances its clock first and skips the event if the child was replaced,
closed or hidden. A tagged resize follows the child even when the parent
has focus. Tagged keystrokes require child focus. Untagged input follows
the focused pane. Session numbers belong to one controller; zero means
there is no current child scene.

`frame.request_repaint_for(.Child, delay_ns)` invalidates just the child.
Each pane keeps its earliest deadline. Disposing the child cancels its
pending repaint and leaves the parent's deadline intact.

`start_file<S, M>(path, move opts, now_ns, create)` restores settings with
only `std.sys.Fs`. Call `r.host.frame.storage.flush(path)?` when
`r.host.frame.saves` changes, including after the final turn.

## Desktop and storage

`run` takes a mutable host and leaves the model available after shutdown.
Use `ui.WindowHost.now_ns()` at creation. Set `Options.viewport` to a
`ui.app.WindowSpec` for the initial size, origin, minimum size, toolbar,
motion preference, visibility and theme. The host intercepts window closes.
For custom fonts or platform access, open a
`ui.app.Runner<ui.app.Main, carmine.Event<M>>`, defer `runner.close()`,
configure `runner.font(...)`, then call `carmine.next(mut runner, mut h)?`
until it returns false. After changing state between turns, invalidate the
runner or request a repaint. `Runner.open_headless` still opens native
offscreen handles. The runner owns native input routing and presentation.

For file persistence, provide `ui.WindowHost` and `std.sys.Fs` in the
executable. In the counter, replace startup and
the run call with:

```blood
let h = carmine.run_file<Counter, Action>("counter.json", move options, create)?
```

Use a private, application-specific path in an existing directory. A missing
file starts empty. Read, UTF-8 and JSON failures propagate. `run_file` writes
the latest completed snapshot after each turn with a save. The default
interval is 30 seconds; zero leaves manual and final saves enabled.
`persist: false` skips reads, writes and save callbacks. `remember_size`
controls restoration of the last usable standard-window size. `Storage.set`
and `get` handle strings; `put_value` and `value<T>` encode typed settings.
Use trusted application keys. For custom storage, load before `start` and
flush `h.frame.storage` when `h.frame.saves` changes.

## Embed a child window

For an opt-in Linux x86-64 alternative, the [X11 adapter](glx/README.md#standalone-git-application)
presents `Windowless` scenes in two top-level X windows using GLX and Cairo.
It requires an explicit display owner and pump. It doesn't change `run`,
`next_pair`, the default renderer or the meaning of `.OpenGl`.

Call `frame.show_child_saved("tools", "Tools", 280.0, 160.0)` to remember
one child size independently of the parent. Saving or accepting a child
close records the size when `persist` and `remember_size` are enabled.
After restart, show the child explicitly with the same key. A different
key or either invalid saved dimension selects both supplied defaults.
Hiding and showing the same child keeps its session and size.

Use `next_pair` in place of `run` when the application needs a second
desktop window. The runner creates separate scenes for `.Parent` and
`.Child`. Both views read the same model and send messages to the same
update function. For example, add this view beside the counter's `draw`:

```blood
priv fn details(model: Counter, f: carmine.Frame, mut v: ui.View<carmine.Event<Action>>) {
    let label = if f.child.window.focused { "Active" } else { "Details" }
    v.col("details", ui.Box { gap: 8.0 }) { mut v =>
        v.text("value", "$label: ${model.count}", ui.StyleId.none())
        v.button("add", "Add one", .Message(.Add))
    }
}
```

After creating `host`, drive both windows in the `ui.WindowHost` scope:

```blood
let runner = ui.app.Runner.open<carmine.WindowId, carmine.Event<Action>>()
defer runner.close()
let _ = host.frame.child.show("Details", 320.0, 180.0)
while carmine.next_pair(mut runner, mut host, details)? {}
```

`show` returns false for an invalid size. `hide()` keeps the scene alive;
`show` restores it with its existing dimensions. Native focus and size
changes arrive as `ChildWindow(info)`. The window manager controls keyboard
focus. Tag window-specific widget actions in your message type.

Handle `ChildClose` with `f.child.cancel_close()` to keep the window open.
Otherwise the next shell pass removes the child. To initiate the same
cancelable request from the embedding loop, call
`host.dispatch(ui.WindowHost.now_ns(), .ChildClose)`. `f.child.dispose()`
skips the veto. Parent repaint deadlines, storage and save hooks continue
after child disposal. `OpenChild` leaves the parent alive; callers can
handle this error and continue the loop. Closing the parent ends both
windows. See [native integration](native_integration_tests.blood) for OS
events and [windowless tests](windowless_tests.blood) for logical input,
focus, veto and parent-only updates.

## Browser embedding

Start with `platform: .Web`, pass the host to `WebRunner.open`, then drive
the surface from browser callbacks:

```blood
let r = carmine.WebRunner.open(move h)?
let header = r.step(0, ui.engine.EV_TICK)?
let resized = r.step(1, ui.engine.EV_RESIZE, 0, 10240, 7680)?
```

The resize above sets 640 × 480 logical points in sixteenths. Translate or
filter input before `step`. Read the returned `ui.web.FrameHeader` and use
`r.surface.copy_*` to present its data. Schedule the earliest wake from
`r.host.frame.deadline()` and `r.surface.wakeup()`. Use `r.send` for
application events, `EV_QUIT` for a cancelable close, and `r.host.finish()`
on teardown. The embedding page supplies the browser event bridge, canvas,
clock, rendering and local storage. Serialize `Storage` with `std.json`.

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
`next`, `next_pair`, the desktop counter and native integration tests
require a working native UI backend. Even `Runner.open_headless` uses
native offscreen handles and needs a working wgpu backend. A failed
native open remains an error.

Explicit `.OpenGl` selection fails
with `.UnsupportedRenderer`. There is no direct graphics context, screenshot
API, arbitrary window hierarchy, automatic system-theme listener, native
raw-event filter, or widget-memory snapshot. The browser surface uses its
default shell theme; draw code can read the requested theme from the frame.
Only application settings and standard-window dimensions persist.
