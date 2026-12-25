# Carmine

Carmine hosts one application model and one root view. A creator restores the
model, an update function handles typed events, and a draw function declares
the view. The same model can run in a desktop window, on a browser surface,
or under an explicit clock in a test.

Use Blood 0.0.23. From the package root, resolve the official UI packages with
`blood pkg lock`. Run `blood run carmine.counter.main` in a desktop session or
`blood test` for the fixtures. The [counter](examples/counter.blood) uses the
default fonts and keeps its snapshot in memory.

## Lifecycle

`App<S, M>` stores two noncapturing functions. Put long-lived state in `S`.
Wrap widget actions in `Event.Message` and keep draw repeatable: the toolkit
can declare the view again for layout without delivering a new message.

`start` checks the renderer and viewport, applies saved standard-window
dimensions, then invokes the creator once. Return `.Err(.Initialization(reason))`
to stop before opening a window. The creator can read `Frame.storage`,
`Frame.options.platform`, `Frame.options.viewport.theme` and `Frame.window`.
`Frame.updates` counts delivered updates, excluding save and exit.

For example, using the counter callbacks:

```blood
let opts = carmine.Options {
    title: "Counter"
    platform: .Headless
    save_interval_ns: 0
}
let app = carmine.App<u64, Action> { update, draw }
let h = carmine.start(move opts, carmine.Storage.new(), 0, move app, create)?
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

## Desktop and storage

`run` takes a mutable host and leaves the model available after shutdown.
Use `ui.WindowHost.now_ns()` at creation. Set `Options.viewport` to a
`ui.app.WindowSpec` for the initial size, origin, minimum size, toolbar,
motion preference, visibility and theme. The host intercepts window closes.
For custom fonts or platform access, open a
`ui.app.Runner<ui.app.Main, carmine.Event<M>>`, defer `runner.close()`,
configure `runner.font(...)`, then call `carmine.next(mut runner, mut h)?`
until it returns false. After changing state between turns, invalidate the
runner or request a repaint. Use `Runner.open_headless` for a display-free
turn. The runner owns native input routing and presentation.

For file persistence, provide `ui.WindowHost` and `std.sys.Fs` in the
executable and grant filesystem access. In the counter, replace startup and
the run call with:

```blood
let h = carmine.run_file("counter.json", move options, move app, create)?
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

Desktop rendering and display selection follow the installed UI host,
including Wayland and X11 where available. Explicit `.OpenGl` selection fails
with `.UnsupportedRenderer`. There is no direct graphics context, screenshot
API, secondary viewport manager, automatic system-theme listener, native
raw-event filter, or widget-memory snapshot. The browser surface uses its
default shell theme; draw code can read the requested theme from the frame.
Only application settings and standard-window dimensions persist.
