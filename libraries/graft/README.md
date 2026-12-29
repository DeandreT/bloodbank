# Graft

Graft composes lazy streams, one-result computations and bounded output queues in Blood 0.0.26. The root package uses the standard library.

Keep `.Scheduler` in both `caps` lists in your standalone `package.blood`,
even if you only pull streams:

```blood
Package {
    name: "orchard"
    toolchain: "0.0.26"
    src: "."
    caps: [.Scheduler]
    deps: [
        Dep {
            name: "graft"
            source: .Git {
                url: "https://github.com/DeandreT/bloodbank.git"
                rev: "29027aebbafd2363bd9f4ebf55b7121fbcb288be"
                path: "libraries/graft"
            }
            caps: [.Scheduler]
        }
    ]
}
```

Supply a `std.tasks.Tasks` provider when you run task operations.

## Pull a stream

```blood
namespace orchard

priv fn ripe(score: u64) -> bool { score >= 8 }
priv struct Price {}

impl graft.Transform<u64, u64> for Price {
    fn apply(mut op: Self, move value: u64) -> u64 { value * 3 }
}

pub fn prices() -> Vec<u64> fails { graft.Error } {
    let scores = graft.items<u64>([5, 8, 9, 6]).filter(ripe)
    let input = graft.Stream.map<graft.Filtered<graft.Items<u64>, u64>, u64, Price, u64>(
        move scores, Price {}
    )
    let out: Vec<u64> = []
    while !input.collect(mut out)? {}
    out
}
```

This finite input yields `[24, 27]`. `collect` appends to the caller's vector. `fold` passes a mutable accumulator and an owned item to a callback with signature `(mut A, move T) -> Result<(), graft.Error> from {}`. Both return `true` at end and yield after at most 64 pulls. A failure preserves the accumulated prefix. `try_map` consumes a rejected item and lets the caller resume on the next item.

`poll()` returns `.Item(value)`, `.Pending` or `.End`. A stream stays ended. `take(0)` never polls its input. `chain` waits for the left stream to end. `merge` alternates which side gets the first chance and checks the other side on pending. `then` holds one child future until completion.

For external inputs, arrange notification before checking readiness and yield to the event loop on pending. Avoid spinning on an idle source. Reschedule promptly when an adapter yields for its work budget, including after 64 consecutive filter misses. Implement `graft.Source<T>` on the state and pass it to `unfold` for a stream or `lazy` for a single result. The trait declares `from {}` on `pull`; implementations inherit that promise.

`map` takes a `Transform<T, U>`. For `try_map`, implement `TryTransform<T, U>` with `fn try_apply(mut op: Self, move value: T) -> U fails { graft.Error }`. Both consume the input, may update their own state, and return an independent value.

Use `std.Storable` input items for `map`, `try_map`, `fold`, `then`,
`zip` and `chunks`. A continuation's child state and the job states and
results retained by `buffered` and `buffered_jobs` must also be storable.
For example, convert a borrowed slice to an owned vector before passing
it through these adapters.

`items`, `ready` and buffered polling require `graft.Payload` outputs. Its `owned` method returns a value that can outlive the input. Graft supplies implementations for numeric values, booleans, unit, strings, pairs, vectors, options, results and `graft.Error`. Strings and vectors may allocate when an item leaves borrowed state. For a record, implement `Payload` on the record itself:

```blood
namespace orchard

pub struct Label { pub text: str }

impl graft.Payload for Label {
    fn owned(value: Label) -> Label { Label { text: value.text.clone() } }
}
```

Job state can hold a function pointer and never needs cloning. `then` takes a `Continuation<T, R, U>` whose `start` method consumes the input and builds an independent `Future<R, U>`. A pending child remains in place until it produces a value or fails.

## Retain partial input

```blood
namespace orchard

pub fn first_batch() -> graft.Poll<Vec<(str, u64)>> fails { graft.Error } {
    let names = graft.items<str>(["pear", "apple", "plum"]).peekable()
    let first = names.peek()?
    if first is .End { return .End }
    let pairs = names.into_stream().zip(graft.items<u64>([8, 6, 9]))
    let batches = pairs.chunks(2)?
    batches.poll()?
}
```

The first batch contains `("pear", 8)` and `("apple", 6)`. Keep the cursor between polls to read the tail. `peek` returns an owned copy and `poll` consumes the cached item. `zip` polls only missing sides, retaining at most one item per side across `.Pending` and recoverable errors. It ends when either side ends and discards any unmatched item. `chunks(n)` rejects zero, retains a partial group across pending and errors, and emits a short final group once. Each call pulls at most `n` items. These adapters require `Payload` for retained items.

## Drive several futures

```blood
namespace orchard

priv struct Countdown { priv remaining: u64 }

impl graft.Source<str> for Countdown {
    fn pull(mut s: Self) -> graft.Poll<str> fails { graft.Error } {
        if s.remaining == 0 { return .Item("ripe") }
        s.remaining -= 1
        .Pending
    }
}

pub fn harvest() -> Vec<str> fails { graft.Error } {
    let jobs: Vec<graft.Future<Countdown, str>> = [
        graft.lazy<Countdown, str>(Countdown { remaining: 2 }),
        graft.lazy<Countdown, str>(Countdown { remaining: 0 }),
    ]
    let stream = graft.buffered_jobs(move jobs, 2, .Completion)?
    let out: Vec<str> = []
    while !stream.collect(mut out)? {}
    out
}
```

The first poll starts the work. `buffered_jobs` owns a finite vector and polls only the active range. For a stream that produces jobs on demand, use `buffered`; it pulls only while slots remain. `.Completion` yields the first observed result. `.Input` preserves submission order, including errors. Completed results waiting behind an earlier job count toward the limit. Zero capacity fails with `.InvalidLimit`. Use `Window.new` and `offer` for dynamic admission; `offer` returns a refused job intact. An empty window reports `.End` and accepts new work later.

`ready` wraps a value. `first` takes one result from a stream and fails with `.MissingValue` on empty input. A future retires after either success or failure. `select` checks the left future first and leaves the other available. `boxed` places the concrete future in owned heap storage. Its state type remains visible; callbacks must not keep pointers into mutable state across polls.

## Wake individual jobs

Use `WakeQueue` for sparse completions. One driver owns the jobs and polls at most one ready job per `poll()` call. Admission installs a registration and queues the initial check. Register the producer before checking readiness, then recheck its state. Publish data before calling `wake()`. A wake that precedes the first check coalesces with admission. A wake during the check schedules another turn if the job remains pending.

For a scoped worker, bind `let producer = r.sender()` before `fork { producer.wake() }`. This `WakeRef` borrows the synchronized state and supports `wake()` and `abort()`. Join the worker before closing `r`. The driver keeps the queue and the linear registration. Use `r.share()` when a separate owner needs an independent lifetime; each share is itself linear.

```blood
namespace orchard

priv struct Delivery { priv text: str, priv started: bool = false }

impl graft.Runnable<str> for Delivery {
    fn resume(mut job: Self, wake: graft.Registration) -> graft.Turn<str> fails { graft.Error } {
        if !job.started {
            job.started = true
            return .Idle
        }
        .Item(job.text.clone())
    }
}

pub fn deliver() -> graft.Turn<str> fails { graft.Error } {
    let q: graft.WakeQueue<Delivery, str> = graft.WakeQueue.new(2)?
    defer graft.WakeQueue.close(move q)
    let offered = q.offer(Delivery { text: "picked today" })
    match move offered {
        .Err(_) => fail .Closed,
        .Ok(r) => {
            defer graft.Registration.close(move r)
            let initial = q.poll()?
            if !(initial is .Idle) { return initial }
            let _ = r.wake()
            q.wait(1_000_000)?
        },
    }
}
```

Here the caller supplies the notification. A producer can also borrow the registration passed to `resume` and share it for later use. Close each owning registration and the queue exactly once. Closing a registration only releases that handle. `abort()` schedules `.Aborted` once, even if a result arrives during cancellation. Cancellation takes effect when the driver regains control. Completed, cancelled and closed registrations cannot schedule a reused slot.

`offer` returns the job intact on refusal. Capacity must be positive. The ready FIFO holds one entry per notified job and jobs retire on success, error or cancellation. `.End` means the queue is empty and can accept more work. A job returning `.End` without a value fails with `.MissingValue`. `.Yield` means schedule another turn; `.Idle` means wait for notification. `wait(timeout_ns)` checks, parks on a buffered notification when idle, then rechecks. A timeout can return `.Idle`. Do not loop on `.Idle`.

Ordinary futures treat `.Pending` as idle and require an external wake. For a queued filter search, `input.first_matching(predicate)` requests another turn after 64 misses. Custom jobs can return `.Yield` for cooperative progress. `EitherSource.left<A, B>` and `EitherSource.right<A, B>` let two source types with the same output share a queue via `lazy`. Jobs may own heap data and must be safe to move. The queue provides neither stable addresses for self-references nor a worker pool.

### Deliver notified jobs in input order

For the `Delivery` example, use these bindings to keep admission order:

```blood
let q: graft.OrderedWake<Delivery, str> = graft.OrderedWake.new(2)?
defer graft.OrderedWake.close(move q)
```

`OrderedWake` uses the same `offer`, `poll`, `wait` and registration operations. Only notified jobs run after the initial check. A poll delivers a buffered head first or runs at most one job. Results require `Payload` because the driver retains them by slot and returns an independent value. `len()` counts both pending jobs and undelivered outcomes.

If B fails before A finishes, its registration retires immediately. At capacity two, `offer` still returns C intact in `.Err`. After A wakes, delivering A frees one place. You can resubmit C then. The next poll reports B's error once and frees the second place before running C. Cancellation follows the same ordering. Keep draining after an error to receive later results. `.Yield` requests another turn and `.Idle` waits for a wake; neither restores capacity. Close the driver to discard remaining work.

### Cancel a batch and reuse its slots

When one lookup succeeds, the driver can stop the remaining lookups even if their producers have released every registration. For example, after taking the first usable answer from a completion queue, drain its outstanding jobs before starting another search:

```blood
namespace orchard

pub fn retire_lookups<J: graft.Runnable<str>>(mut lookups: graft.WakeQueue<J, str>)
    -> u64 fails { graft.Error } {
    let newly_cancelled = lookups.abort_all()
    while lookups.len() > 0 {
        let outcome = try lookups.poll()
        match move outcome {
            .Err(e) => { if !(e is .Aborted) { fail e } },
            .Ok(_) => fail .MissingValue,
        }
    }
    newly_cancelled
}
```

`abort_all()` marks every still active job and returns the number newly cancelled. It scans allocated slots under the scheduler lock. Already queued jobs keep their positions. Sleeping jobs become ready for cancellation without a producer wake. The driver releases a job when it processes the cancellation, skips its next resume and reports `.Aborted` once. Capacity returns on delivery. A later admission is independent of that cancellation request. Close each registration you own and eventually close the queue, even after draining. Closing early discards undelivered outcomes. Separately started work needs its own stop and join.

`OrderedWake.abort_all()` preserves completed values and errors waiting behind earlier admissions. Drain in input order, handling those outcomes as well as `.Aborted`. Schedule the next turn on `.Yield`. No external notification is needed to finish draining if you admit no more jobs.

## Stop a group on its first error

`graft.consume(move input, limit)?` takes a stream of `Runnable<()>` jobs. The driver interleaves them on the caller's thread. It requires a positive limit and holds at most that many jobs. Each `poll` tries at most one input pull when there is room and resumes at most one notified job. A successful admission returns `.Item(registration)` before the first resume. Transfer that owning registration to the producer or close it if the job schedules itself.

```blood
namespace orchard

pub struct Inspect { pub score: u64 }

impl graft.Runnable<()> for Inspect {
    fn resume(mut job: Self, wake: graft.Registration) -> graft.Turn<()> fails { graft.Error } {
        if job.score == 0 { fail .Rejected(0) }
        .Item(())
    }
}

pub fn inspect<S: graft.Source<Inspect>>(move input: graft.Stream<S, Inspect>)
    -> bool fails { graft.Error } {
    let driver = graft.consume(move input, 2)?
    defer graft.Consume.close(move driver)
    let driving = true
    while driving {
        let step = driver.poll()?
        match move step {
            .Item(r) => graft.Registration.close(move r),
            .Yield => {},
            .Idle => { driving = false },
            .End => return true,
        }
    }
    false
}
```

This example stops and releases the group if the input stalls. For a resumable input, retain the driver on `.Idle` and arrange another poll when the input or a job signals readiness. `.Yield` requests another turn. `pulls()` counts input checks, including pending and end; `polls()` counts job resumes. On the first observed input or job error, the driver drops the remaining input and jobs, invalidates their registrations, reports the error once and then returns `.End`. `cancel()` stops the group without reporting an error. Always `close` the driver. Cleanup costs O(limit) plus dropping the input. Completed effects remain in place; separately started work needs its own cancellation and join.

## Share one completion

`share_job` returns the sole polling owner and an independent wake registration. Subscribers read the same published success or error without polling the job. For example, this reads a vector after the owner has finished:

```blood
namespace orchard

pub fn readings() -> graft.Poll<Vec<u64>> fails { graft.Error } {
    let work = graft.ready<Vec<u64>>([8, 13])
    let (owner, wake) = graft.share_job<graft.Future<graft.Items<Vec<u64>>, Vec<u64>>, Vec<u64>>(move work)?
    defer graft.SharedJob.close(move owner)
    defer graft.Registration.close(move wake)
    let early = owner.subscribe()?
    defer graft.Subscription.close(move early)
    let _ = owner.poll()?
    let late = owner.subscribe()?
    defer graft.Subscription.close(move late)
    late.read()?
}
```

Drive the owner on `.Yield` or after waking an idle job. Its terminal turn is `.Item(())` or the original error, followed by `.End`. `read()` returns `.Pending` until publication; `wait(timeout_ns)` checks, parks and rechecks. Keep the driver running while another task waits. For a scoped task, bind `let reader = sub.reader()` before the fork and join before closing `sub`. Closing a subscription withdraws only that waiter. Closing an unfinished owner publishes `.Aborted`; completed subscriptions retain the cached result after owner close. Close each subscription, registration and owner exactly once.

Outputs must implement `Payload`, `std.Portable` and `std.Storable`. The job stays local. The shared mutex protects the outcome and pending listeners. Publication and each successful read copy the payload under the lock, so keep `Payload.owned` short and avoid calling back into the same cell. Each pending subscriber uses one buffered notification channel. Registration takes amortized O(1); withdrawal and publication take O(number of pending listeners) plus payload copying. Late subscribers need no notification. The cache lives until the last owner or subscriber closes.

## Run scoped work

```blood
namespace orchard

priv fn inspect(i: u64) -> Result<u64, graft.Error> { .Ok(i + 100) }

pub fn labels() -> Vec<u64> fails { graft.Error } {
    provide { std.tasks.PoolTasks } {
        graft.try_join(12, 3, inspect)?
    }
}
```

`try_join` runs bounded indexed work, cancels siblings on the first failure and returns successful results in index order. `first_success` cancels on success and reports the lowest-index error if every job fails.

`join` forks both closures in one scope before waiting for either. Their output types can differ. The returned pair follows argument order. For fallible operations, return `Result` values from the closures; even if both fail, the pair retains both errors. Workers obey Blood's sharing rules. Deterministic fixtures supply `std.tasks.Tasks.Deterministic`.

Pass a live `std.tasks.CancelSource` to `poll_until` on every poll of an abortable stream or future. Cancellation is cooperative: the next poll reports `.Aborted`, then `.End`. Close every owning handle, including shares. `abort_and_wake` publishes cancellation before waking a registered `std.sys.Waker`. `Signal` is a sticky, one-shot notification that also works when wake precedes wait.

## Apply backpressure

```blood
namespace orchard

pub fn dispatch(ch: std.sync.Channel<str>, mut pending: graft.Sink<str>,
    stop: std.tasks.CancelSource) -> bool fails { graft.Error } {
    pending.flush_channel(ch, stop)?
}
```

Create `graft.Sink.new<str>(8)?` and `feed` owned strings. `.None` means queued; `.Some(item)` gives the item back. `flush_channel` leaves unsent items queued on full, cancellation or closure. `receive` distinguishes an empty live channel from a closed, drained one.

For custom output implement `Destination<T>`. `writable` gates `accept`; failed acceptance must leave the item unconsumed. Keep the same destination throughout a flush and close sequence. `forward` stops pulling at capacity, flushes on pending input and closes on end. Once `close` starts, new feeds are refused. On interruption resume with a live cancellation source or use `recover` for unsent values. Already accepted values stay with the destination.

### Schedule forwarding turns

`forward` returns `true` on completion. For a driver that needs to decide when to run again, use `forward_step` throughout a transfer. Keep the same sink, stream and destination across turns.

```blood
let next = sink.forward_step(mut input, mut dest, stop)?
match next {
    .Again => schedule_turn(),
    .WaitInput => await_input(),
    .WaitOutput => await_output(),
    .Done => finish_transfer(),
}
```

These handlers belong to the caller. `.Again` means a full batch drained before the next input check. Schedule one more turn even if no producer wakes you. `.WaitInput` means the source returned pending and the batch flushed. `.WaitOutput` means writing, flushing or finishing blocked. Resume output first. `.Done` means close succeeded and later calls leave both endpoints alone.

Arm both readiness notifications before polling and retain signals until handled. For example, a producer can publish data and call `graft.Signal.wake` on a caller-owned one-shot signal. Keep an input wake received during an output wait for the next `.WaitInput`. Wake a parked driver on cancellation too. A cooperative filter can return pending after a bounded search; arrange a later turn in that case. Park on a blocked device only with a reliable wake, and use a delayed retry when the source mixes both behaviors. The sink never registers a wake itself.

For bytes, `reader` adapts a chunk stream to bounded reads. `write_all` keeps its position through partial writes to a `ByteOutput`. `transfer` copies one bounded read at a time and reports progress through `count`. These adapters rely on the caller's device readiness and wake mechanism. They do not close the underlying device.

See the sibling `*_tests.blood` files for controlled delays, interrupted flushes, partial byte transfers and task providers.

## Read lines and write byte segments

```blood
namespace orchard

pub fn next_label() -> graft.Turn<str> fails { graft.LineError } {
    let stop = std.tasks.CancelSource.new()
    defer std.tasks.CancelSource.close(move stop)
    let input = graft.items<Vec<u8>>([[112, 195], [169, 13], [10]])
    let labels = graft.reader(move input).lines(32)?
    labels.poll(stop)?
}
```

`Reader.lines(max_bytes)` takes over at the current byte position. A positive limit counts payload bytes, excluding LF and the CR in CRLF. A bare CR is data. `.Item` carries one owned UTF-8 line, including an empty line. A nonempty final tail is delivered once. `.End` is permanent. The reader holds at most the limit in accumulated bytes, a possible CR and the current source chunk. Bound chunk sizes upstream if total memory must be capped.

`.InvalidUtf8(at)` reports a zero-based byte offset in the consumed payload. A missing continuation byte gives the end offset, equal to the payload length. `.TooLong` reports once when the payload exceeds the limit; subsequent polls skip to LF or EOF before resuming. Size takes precedence over decoding. `.Input(cause)` preserves the partial line for a retry. Each poll spends at most 256 steps on bytes and chunk pulls, plus validation and copying of one line.

`let send = graft.write_all_vectored([[], [65, 66], [67]])` takes ownership of the byte vectors. Call `send.poll(mut dest, stop)?` with the same `ByteOutput` throughout. It skips empty segments and offers one contiguous suffix per call. `.Item(())` marks completion once, then `.End`. No flush or close is implied. A zero or excessive count fails with `.InvalidLimit`; destination end fails with `.Closed`. An error or pending write must accept no bytes. Keep the vectors alive by retaining `send` until completion.

Keep both cursors across calls. Schedule another turn on `.Yield`. The writer may need extra turns to skip empty segments. `.Idle` forwards a pending read or write without arranging a wake. A cooperative source can still have buffered data: after 64 misses a filter returns pending even if the next chunk matches. Schedule a bounded later turn for such sources.

Park only when the device guarantees a readiness notification. Arm that notification before checking readiness, and wake the driver on cancellation too. Avoid tight polling loops on blocked devices. If pending can mean either a cooperative pause or a device stall, combine readiness notifications with a delayed retry. `.Aborted` preserves the cursor position; pass a fresh cancellation source to resume.

## Verification

Run the stream, future, I/O and sink fixtures natively. Run the scoped task fixtures on VM fibers for deterministic scheduling.

```sh
blood test adapters_tests.blood future_tests.blood io_tests.blood lines_tests.blood segments_tests.blood sink_tests.blood stream_tests.blood wake_tests.blood workflows_tests.blood --engine native
blood test --engine vm tasks_tests.blood
```

## License

MIT. See [LICENSE](LICENSE).
