# pulsus

Pulsus measures heartbeat and publication counter changes independently between
adjacent samples. It uses Blood 0.0.27 with no dependencies or host capabilities.

## Read a pair

Run `blood test progress_tests.blood` in the package directory. The first test
shows a producer whose heartbeat advanced while its publication count stayed
the same.

```blood
namespace pulsus

test "a heartbeat can advance without a publication" {
    let first = Sample { timestamp: 40, generation: 3, heartbeat: 21, publications: 9 }
    let next = Sample { timestamp: 45, generation: 3, heartbeat: 22, publications: 9 }
    assert compare(first, next)? == Progress.Delta { heartbeat: 1, publications: 0 }
}
```

`pulsus.compare` returns the two observed increments. A zero means the counter
was unchanged at the endpoints. The samples cannot establish current liveness,
identify missed updates or explain why a counter stayed still.

## Follow one stream

Start with `pulsus.Observer.new(first)` and call `observer.observe(next)` for
each subsequent sample. The observer keeps only the last accepted sample.

1. Supply timestamps on one increasing timeline in any consistent unit.
   Equal or earlier timestamps fail with `UnorderedTime`, even across generations.
2. Change the generation identifier whenever the counters restart. Any different
   identifier yields `Unknown` and starts a fresh baseline, even if both counts
   increased. Identifiers have no numeric ordering.
3. Within a generation, a decrease fails with `HeartbeatRegressed` or
   `PublicationsRegressed`, checking heartbeat first. Pulsus never assumes a wrap.
   A failure leaves both counters, the generation and the timestamp intact.
