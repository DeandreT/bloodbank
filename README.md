# Graft

Graft composes lazy streams, one-result computations and bounded output queues in Blood 0.0.23. The root package uses the standard library. Task operations require the `Scheduler` capability and a `std.tasks.Tasks` provider.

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

`items`, `ready` and buffered polling require `graft.Payload` outputs. Its `owned` method returns a value that can outlive the input. Graft supplies implementations for numeric values, booleans, unit, strings, pairs, vectors, options, results and `graft.Error`. Strings and vectors may allocate when an item leaves borrowed state. For a record, implement `Payload` on the record itself:

```blood
namespace orchard

pub struct Label { pub text: str }

impl graft.Payload for Label {
    fn owned(value: Label) -> Label { Label { text: value.text.clone() } }
}
```

Job state can hold a function pointer and never needs cloning. `then` takes a `Continuation<T, R, U>` whose `start` method consumes the input and builds an independent `Future<R, U>`. A pending child remains in place until it produces a value or fails.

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

For bytes, `reader` adapts a chunk stream to bounded reads. `write_all` keeps its position through partial writes to a `ByteOutput`. `transfer` copies one bounded read at a time and reports progress through `count`. These adapters rely on the caller's device readiness and wake mechanism. They do not close the underlying device.

See the sibling `*_tests.blood` files for controlled delays, interrupted flushes, partial byte transfers and task providers.

## Verification

Run the stream, future, I/O and sink fixtures natively. Run the scoped task fixtures on VM fibers for deterministic scheduling.

```sh
blood test future_tests.blood io_tests.blood sink_tests.blood stream_tests.blood --engine native
blood test --engine vm tasks_tests.blood
```

## License

MIT. See [LICENSE](LICENSE).
