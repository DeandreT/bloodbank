# Paneo

Paneo models interactive windows in Blood 0.0.27. It tracks changes to
application state, lays out keyed elements and routes input to focused
controls. You supply the event loop, clock, text measurements, drawing
backend and platform services.

Use dependency name `paneo` and Git path `libraries/paneo`. Pin a full
repository revision that includes the package. Paneo uses the standard
library and requires no capabilities, transitive grants, FFI or callback
permissions. See the [MIT license](LICENSE).

## Follow an edit through the application

```blood
namespace sample

pub fn change_title() -> u64 {
    let app = paneo.Application.new()
    let titles = app.store<str>()
    let panels = app.store<u64>()
    let title = titles.insert("Notes")
    let panel = panels.insert(0)
    let reads = paneo.Dependencies.new()
    let _ = reads.read(titles, title)
    app.replace_reads(panel.id(), move reads)
    let _ = titles.update(mut app, title) { mut text => text.push("!") }
    let affected = app.take_dirty()
    let _ = panels.release(mut app, panel)
    let _ = titles.release(mut app, title)
    affected.len()
}
```

The edit marks two entities dirty: the title and its panel. `take_dirty()`
drains the set. Each reachable reader appears once, even in a cycle.
Use `track(reader, source)` for a single edge. For a changing set of reads,
collect `Dependencies` and call `replace_reads` after a successful pass.
Discarding an unfinished pass preserves the previous dependencies.

Keep each application with its own stores, streams and handles. IDs can
coincide across applications. `insert` returns one claim on a value. `read`
borrows it, and `update` edits it exclusively and then notifies readers.
Use `retain` for a second claim. A cloned handle aliases the original claim.
`weak()` takes no claim; `upgrade` acquires one while the entity lives.

Release claims explicitly. `release` returns `Invalid` for a spent claim
or the wrong store, `Retained` while another claim exists, and `Final`
with the owned value on last release. Dropping a handle leaves its claim in
the store. `Store.close(move store, mut app)` retires the remaining values.

## Deliver changes and work

`app.observe(source, owner)` subscribes to edits. `app.on_release(source, owner)`
requests a one-shot final notice. Both take entity IDs. A new registration
with a retired endpoint is inactive. Releasing a source cancels outstanding
edits; an existing final notice remains cancellable until dispatch. Releasing
the owner cancels all its pending deliveries. Use `app.is_subscribed(token)`
to check a registration and `app.unsubscribe(token)` to cancel it.

Call `app.dispatch(limit)` with a receiver for the application, delivery and
change. Edits to the same source coalesce until delivery begins. Receivers
run in registration order. A receiver can cancel later deliveries or enqueue
another change. Recursive dispatch of the same queue returns zero. Use
`has_notifications()` to schedule another turn.

Create a typed stream with `app.events<str>()`. `subscribe` takes the
application, source and owner. `emit` queues one payload for the subscribers
present at emission. `dispatch` lends each payload in FIFO order. Both
dispatch limits count dequeued items, including items whose recipients
cancelled. `Events.close` discards the queue and removes its registrations.

`TaskQueue` accepts results for weak targets. `AssetCache` shares a pending
load between readers of a trusted key. Start a producer only for `Start`.
The caller runs workers and delivers completions. Publish accepted results
on the application thread with the queue or cache's `frame` method.

Use `queue.cancel(id)` to discard a ticket and any staged reply. To also
stop its producer, replace `queue.cancel_worker(id, token)` with
`queue.cancel_worker(id) { token.cancel() }` inside the caller's
`std.tasks.Tasks` scope. This keeps your scheduler's cancellation hooks.
With a dedicated `std.tasks.CancelSource`, you can instead call
`queue.cancel_worker(id) { source.cancel() }` without a scheduler.
The queue calls the closure once, synchronously after removal. A foreign
or spent ticket returns `false` without calling it.

## Drive a frame

1. Create a `WindowHost` with `app.windows()`. `open` reserves a `WindowId`
   for one window lifetime. Attach a surface and use `id.owner()` for
   subscriptions after `Opened`. Request activation explicitly.
2. Deliver queued notifications and events. `host.route` resolves a live
   window from a delivery's owner. Commit requests with `host.frame`.
   Decide each close before resize or redraw. A veto preserves other
   requests. Process the returned lifecycle events in order.
3. Drain `app.take_dirty()` once and pass the same slice to each host's
   `draw`. Each scheduled window gets one visit. Reconcile keyed children
   or update bound readers, lay out the elements and refresh pointer and
   semantic state. A request returned from a draw visit joins the next frame.
4. Use `prepaint` and `paint` to visit elements for your backend. The caller
   owns the graphics surface, resources and presentation.

`ElementTree` supports row, column and grid layout, absolute children,
clipping and scrolling. `Grid` resolves fixed and weighted tracks and
spanning cells. `VirtualList` builds the visible range plus overscan and
stores height corrections for measured rows. Remap a saved `ListAnchor`
by item key when sorting. Supply actual measurements after reflow.

Send pointer input to the active window. The application owns drag data;
`DragPayload` identifies it for the gesture. `TextInput` uses UTF-16 code
unit offsets for selection, marked text and commits. Supply measured
clusters to `InputGeometry` for caret hits and candidate rectangles.
Refresh the geometry after scrolling or reflow. The host handles text
shaping, input method sessions and platform drag operations.

## Route keys and timers

Keep one `WindowKeys` per window lifetime, with a stable mounted element
key and a `Keymap`. Feed `host.keyboard` a `Press` or `Timeout` and monotonic
milliseconds. Schedule the next wake from `keys.bindings.deadline()`.

- Keyboard routing requires a live active window, a laid-out mount and an
  eligible focus path. Opening and unmounted routes return `None` without
  scheduling layout. Input for another window leaves the pending chord intact.
- Use `set_modal` for the innermost dialog. Focus outside that subtree blocks
  delivery. Capture and bubble visits stay inside the boundary.
- A buffered prefix counts as handled. Completion and expiration use the
  current focus path. Replay delivers the original text once to the target
  in bubble phase. `Stop` ends one effect; a subsequent raw stroke in the
  same batch still reaches its target.
- Forward lifecycle events to `keys.observe` to cancel promptly. Dispatch
  also checks focus and activation revisions, so deactivation followed by
  reactivation invalidates a pending prefix even between input events.
  Keep the original window ID on timer wakes; a closed window's wake cannot
  target its replacement.

## Publish accessible controls

Supply `Semantics` by element key. Call `host.sync_semantics` after layout,
activation changes or external focus changes. Publish removals before
reusing keys. A failed sync preserves the last valid tree and bindings.
Opening and closed windows have no published route. On reactivation,
sync again to restore the focused state for the live window.

Pass the current descriptions, modal focus root and `SemanticHandle` to
`host.semantic_action`. The host checks the active window, visible layout,
focus binding and supported action at delivery time. Hidden, disabled,
rebound and unmounted controls reject stale requests. The current dialog
limits both target selection and propagation.

An accepted focus request updates the semantic projection immediately.
Apply the changed nodes in tree order, including both the old and new
focus when they differ. Successive modal focus moves keep the published
focus aligned with the current focus tree. For model edits, redraw and
sync the resulting descriptions. The application publishes these updates
through its platform accessibility interface.

## Explore the package

The [catalog example](src/catalog/example_tests.blood) combines a filtered inventory
with a selection inspector. It runs as a display-free package test.
After an initial `blood check`, run the two complementary selections from
this directory:

```sh
blood test --frozen --read-only-store --engine native --skip-tag vm
blood test --frozen --read-only-store --engine vm --tag vm
```

The deterministic fiber carries `@tag("vm")`. The native group includes
the host channel and cancellation cases.
