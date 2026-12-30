# Perfusion

Perfusion coordinates scoped Blood tasks, deadlines, channels and streaming I/O.
It uses the Blood **0.0.27** standard library. Applications choose the service
providers at their entry points. No external package or background singleton is
required.

## Install from Git

In the consuming application's `package.blood`, allow these six capabilities
on both the application and the direct dependency:

```blood
Package {
    name: "sample"
    toolchain: "0.0.27"
    caps: [.Clock, .Fs, .Net, .Process, .Scheduler, .Stdio]
    deps: [
        Dep {
            name: "perfusion"
            source: .Git { url: "https://github.com/DeandreT/bloodbank.git", rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be", path: "libraries/perfusion" }
            caps: [.Clock, .Fs, .Net, .Process, .Scheduler, .Stdio]
        }
    ]
}
```

Run `blood pkg lock` and commit the application's `package.lock` to pin the
resolved revision. A direct dependency needs no separate `Grant`.
For offline use, resolve the Git dependency while connected and keep its
sources available locally alongside the lockfile. The repository examples
stage Perfusion as a local workspace member and skip Git resolution.

Blood checks the installed package's exported service requirements even if
the application uses only a channel. `.Clock` covers deadlines and intervals,
`.Fs` covers file access, `.Net` covers sockets and readiness polling,
`.Process` covers child processes and signals, `.Scheduler` covers tasks and
dedicated threads, and `.Stdio` covers standard streams. At the entry point,
provide only the services the application actually uses.

## Start and join work

```blood
namespace example

pub fn main() {
    provide { std.tasks.PoolTasks } {
        scope {
            let left = fork { 6u64 * 7 }
            let right = fork { 8u64 * 9 }
            let (a, b) = perfusion.join_pair(move left, move right)
            assert a == .Ok(42)
            assert b == .Ok(72)
        }
    }
}
```

Keep the linear `std.tasks.Task` handles from `fork`. `join_pair` preserves
unlike value and error types; `join_all` consumes a linear vector in submission
order. To propagate the first failure and cancel siblings, use `all { ... }`
or `try_batch(count, limit) { i => ... }` with a `Result` per index.
`first_success` keeps trying until a job succeeds. If all fail, the error at
the lowest index wins. The worker bound limits concurrent attempts; a pending
job must never depend on an index still waiting for a worker.

### Collect outcomes as jobs finish

Use [`with_group`](../../examples/perfusion/completions/README.md) with a
positive capacity and a concurrent `std.tasks.PoolTasks` provider. Job
inputs must implement both `std.Portable` and `std.Storable`. The group
starts one scoped worker per slot. Implement `GroupWorker.run_job` and
`GroupController.collect` on the same shareable handler. Blood 0.0.27 trait
methods cannot declare service requirements. `collect` runs on the caller
with exclusive access to the group. Each job returns a `Result`;
the group delivers successes and failures in publication order. Keep an
identifier in the outcome if you need to associate it with a request.

`submit` returns the input in `Full` or `Closed` on refusal. `len()` counts
queued jobs, running jobs and unread results. `try_next()` probes once and
returns `None` when nothing is ready. With outstanding work, `next()` waits
for one result; with none, it returns `None`. Receiving frees one slot.

`close()` stops admission and lets accepted work finish. `cancel()` also
signals the `GroupStop` passed to every job. Check `is_cancelled()` between
steps or call `wait()` to park until cancellation. Jobs must cooperate even
if they start after cancellation. Drain results inside `collect`. Returning
requests cancellation, joins the workers and discards unread results.
An enclosing cancellation can interrupt `next()`. A worker interrupted
while waiting for input closes admission and drains jobs accepted before
closure. Use a provider with enough concurrent workers; inline execution
cannot service a waiting group.

### Choose a task provider

`run { group => ... }` runs its root callback on the current thread under
the supplied `Tasks` provider. For a single-threaded readiness loop, use
`Selector.drive`; it dispatches one handler at a time on the calling thread.
`PoolTasks` runs scoped children on native workers. `blocking(move job)`
transfers an owned `Blocking` job to a dedicated OS thread.
It joins before returning, yielding the waiting pool carrier's slot. Use `fork`
around the call to overlap it with other work. Limit simultaneous launches:
each call starts a fresh thread and creation failures propagate as
`std.sys.IoError`. A running operation must finish or cooperate with shutdown.

```blood
namespace example

priv struct CountBytes { priv text: str }

impl perfusion.Blocking<u64> for CountBytes {
    fn execute(move job: Self) -> u64 { job.text.len() }
}

pub fn main() fails { std.sys.IoError } {
    provide { std.sys.Threads.Live } {
        let sample = CountBytes { text: "sand" }
        assert perfusion.blocking<CountBytes, u64>(move sample)? == 4
    }
}
```

`Threads.Live` requires scheduler authority and is provided separately from
`std.sys.Host`. The job consumes its input on the child thread and
returns an owned result. Use a `Result` value for application errors.

## Messages and shutdown

```blood
namespace example

pub fn send_sample() -> u64 needs { std.tasks.Tasks }
    fails { perfusion.EmptyCapacity, std.sync.ChannelClosed } {
    let queue = perfusion.bounded<u64>(1)?
    defer std.sync.Channel.release(move queue)
    scope {
        let producer = fork {
            let sent = queue.send(17).is_ok()
            queue.close()
            sent
        }
        let accepted = std.tasks.Task.join_ok(move producer)
        assert accepted
        queue.recv()?
    }
}
```

* `bounded` rejects zero. Use `std.sync.Channel.unbounded<T>()` explicitly for
  unbounded storage. `try_send` returns the rejected item on full or closed.
  `send` waits for capacity. Consume queued items before expecting closure;
  drain or close full outputs before joining blocked producers. A `sink()`
  gives a producer handle; releasing the final sink closes sending.
* `oneshot<T>()` returns a linear `Reply` and `Answer`. Consume the reply with
  `send` or `abandon`; consume the answer with `receive` or `close`. Move
  linear endpoints between workers through a channel. A fork cannot take an
  outer linear local by move.
* `Notify.notify_one` picks the oldest waiter or saves one permit. It returns
  false when a permit already exists or the notifier is closed. `notify_all`
  wakes parked waiters and returns their count. It also satisfies earlier
  prepared waits without counting them or spending a saved permit.
  Use `std.sync.WaitFlag.notify_all` for a sticky broadcast.
  `race_three` waits for three such flags and returns
  the winning zero-based index. `race { ... }` accepts arbitrary operations;
  losing arms are cancelled and joined, and any prior side effects remain.
* `Topic.new<T>(readers, retention)` fixes reader IDs at construction. Assign
  one consumer per ID. A lagging reader first receives `.Lagged { skipped }`,
  then the oldest retained value. `latest()` borrows the topic and clones the
  newest value without changing any cursor. Close before joining readers,
  then release. Published values must own their storage and support cloning.
* For a watch, call `changed(reader)` to wait for an unseen value, then
  `snapshot(reader)` to copy and acknowledge the newest value under one lock.
  A publication between these calls replaces the pending value. `snapshot`
  also works alone: it returns `.Pending` when caught up and `.Closed` once
  closed and caught up. An unseen final update remains readable after close.
  Use separate reader IDs for broadcast and watch consumers.

For a scoped worker, create `let waiter = n.waiter()` or
`let reader = feed.reader(id)?` **before** `fork`. Capture that handle in the
worker and keep the owner in the parent. `waiter.wait()` registers a new wait
on each call. `reader.changed()`, `reader.snapshot()`, `reader.try_read()` and
`reader.read()` use the ID checked at construction. Copies of a reader share
one cursor. The handles borrow their owner and need no release. Close the
owner to wake pending workers, join them, then release the owner once.

When work can arrive between checking a queue and waiting, prepare a fresh
wait **before** each check. Have the producer update the shared state under
the queue lock, release it, then call `n.notify_all()`. In the worker:

```blood
loop {
    let pending = waiter.prepare()
    if take_work() { break }
    perfusion.PreparedWait.wait(move pending)?
}
```

`take_work()` checks and claims work under the lock, releasing it before
the wait. Recheck after each wake because another worker may have won.
Each wait consumes its preparation. Reuse the waiter, but call `prepare()`
for every check. A clone keeps the original broadcast boundary, so an old
broadcast can satisfy it immediately, even after close. A preparation borrows
the notifier, reserves no place for `notify_one` and needs no cleanup if you
find work. Finish each iteration before the generation wraps (2^64 broadcasts).

If cancellation interrupts a wait before it receives a signal, native tasks
report `std.tasks.Cancelled`. In Blood 0.0.26 the deterministic VM reports
`std.sync.ChannelClosed` for that receive. Check the scope token to distinguish
cancellation from ordinary closure. An already assigned signal still wins.

```blood
namespace example

pub fn main() fails { perfusion.EmptyCapacity, perfusion.UnknownReader,
    std.sync.ChannelClosed, std.Overflow, std.tasks.Cancelled } {
    let feed = perfusion.Topic.new<str>(1, 1)?
    defer perfusion.Topic.release(move feed)
    feed.publish("idle")?
    assert feed.snapshot(0)? is .Value { value: "idle" }
    feed.publish("starting")?
    assert feed.changed(0)?
    feed.publish("ready")?
    assert feed.snapshot(0)? is .Value { value: "ready" }
    assert feed.snapshot(0)? is .Pending
    feed.close()
}
```
* Guard shared state with `std.sync.Mutex.with`; use `std.sync.Barrier.wait`
  for a reusable rendezvous. `with_permits` returns `.None` on acquisition
  timeout and releases acquired permits on typed failures. A semaphore wait
  observes its time budget; a barrier needs all its participants.

`checkpoint(stop)` checks an owned `std.tasks.CancelSource` and the active
scope. `cancel_on(stop, group)` bridges an external shutdown into a group;
cancel the source **before** joining that bridge. Closing the source only
releases ownership. Use a nested scope for independent cancellation. Calling
`Task.cancel` consumes a handle and signals its scope. To observe cancellation
as a typed result, signal the token and join a task that propagates
`std.tasks.Cancelled`.

## Deadlines and readiness

```blood
namespace example

pub fn next_sample(queue: std.sync.Channel<u64>) -> u64
    needs { std.sys.Clock }
    fails { std.Overflow, std.tasks.Timeout, std.tasks.Cancelled, std.sync.ChannelClosed } {
    let end = perfusion.Deadline.after(5_000_000)?
    perfusion.receive_until(queue, end)?
}
```

Deadlines use absolute monotonic nanoseconds. A zero-budget receive can still
drain ready data. `wait_until` observes a sticky flag. For general scoped
work use `let budget = end.timeout()?` and `with_timeout(budget) { ... }`;
a nonpositive budget skips the body. Timeout cancels and joins work, so
uninterruptible calls can delay the return.

`Interval.new(period_ns)` ticks immediately. `Interval.at` accepts a first
deadline and policy. After a late tick, `Burst` advances one period, `Skip`
picks the next grid point strictly after now, and `Delay` starts a fresh
period from now. `try_tick` uses only `Clock`. `tick` and `sleep_until`
require task sleep and clock readings to advance together.

`Selector.wait` rotates the priority of ready sources and returns an index
into the original slice. Register descriptors, channel receivers, inboxes
and timers in a `std.sync.IoSlot`; deadlines use `std.sync.wait_clock_ns()`.
Read selected channel data with `slot.chan_recv`. Before closing the slot,
call `remove_chan` for every channel registration and handle any returned
item. `drive` stops on timeout, empty input or a false handler result.

## Host services

| Service | Operations |
| --- | --- |
| `std.sys.Net` | `listen`, `connect`, `serve_one`, `read_exact`, `PendingWrite`, `relay`, `receive_packet`, `reply_to` |
| `std.sys.Net` + `Tasks` | `duplex` relays both directions with independent half-close; `read_until` also needs `Clock` |
| `std.sys.Unix` + `Net` | `local_request` writes a request, half-closes, and reads a fixed reply |
| `std.sys.Fs` | `section` uses positional reads; `read_files` adds bounded parallelism via `Tasks` |
| `std.sys.Stdio` + `Fs` | `save_input` caps stdin before atomic replacement; `print_file` streams chunks |
| `std.sys.Process` | `spawn_piped` returns an owned `IoChild`; `run_until` applies a `Clock` budget and preserves exit status |
| `std.sys.Signals` | `watch_shutdown` and `shutdown_within` request cooperative stop on interrupt or termination |

Use `defer std.sys.Net.close_quiet(move fd)` for owned sockets. `serve_one`
closes the accepted peer itself. For nonblocking writes, keep one
`PendingWrite` across retries; wait for writability after backpressure.
`read_exact` leaves a partial prefix in the buffer. `read_until` consumes
any partial frame on timeout. Use blocking sockets for `relay` and `duplex`.
For a resumable frame, keep one `PendingRead` on the same nonblocking stream.
Call `step` with a fresh token after cancellation or a renewed deadline after
expiry. `finish` returns the complete frame. After `EarlyEof`, take the saved
prefix with `PendingRead.into_partial`.

Use `std.sys.bind_udp` for datagrams. Drain piped child output before waiting
if it could fill a pipe; close or abort each child. Install signal watchers
before starting workers and close on the owning thread.

## Execution boundaries

Native scheduling, poll backends, signal masks and child processes depend on
the host. Scheduler fairness follows the selected provider; rotation applies
to ready sources only. There is no detached executor or forced preemption.
On Wasm, workers may execute inline with width one. Avoid any wait that needs
a later fork to run. Native sockets, process pipes and signal handling require
host support. `blocking` requires native thread support; the VM and Wasm return
an unsupported-operation error.

## Run the test suites

The [frame recovery example](../../examples/perfusion/frames/recovery_tests.blood)
uses Perfusion as a separate package with simulated sockets and a virtual clock.
From the repository root, stage the example in an empty directory. The workspace
supplies the toolchain pin for both packages.

```sh
demo=$(mktemp -d)
cp -R examples/perfusion/frames examples/perfusion/workspace.blood "$demo/"
mkdir "$demo/perfusion"
for file in channel host net tasks time topic; do
    cp "libraries/perfusion/$file.blood" "$demo/perfusion/"
done
sed '/^    toolchain:/d' libraries/perfusion/package.blood > "$demo/perfusion/package.blood"
(cd "$demo" && blood test frames/recovery_tests.blood --engine native)
```

From the package root, select the files for each engine explicitly:

```sh
blood test channel_tests.blood group_tests.blood host_tests.blood net_tests.blood tasks_tests.blood time_tests.blood topic_tests.blood --engine native
blood test deterministic_tests.blood fibers_tests.blood --engine vm
```

To inspect either selection, replace `--engine native` or `--engine vm` with
`--list`. The VM selection includes the scoped task, concurrent file, socket,
readiness and fiber simulations. The native selection includes dedicated
threads and pool workers.

For deterministic tests use `std.tasks.Tasks.Deterministic` with
`std.tasks.SimClock` on VM fibers. Native deterministic forks run inline and
the simulation clock does not advance there. The timing and parking tests
use tape parameters for VM execution. The native worker test uses
`std.tasks.PoolTasks`. Other fixtures use `Clock.Test`, in-memory files,
captured standard I/O, test signals and process services, and simulated
sockets with injected short writes and backpressure.

MIT licensed. See [LICENSE](LICENSE).
