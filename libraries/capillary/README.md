# Capillary

Capillary receives a body one borrowed byte slice at a time. It uses Blood
0.0.27 and needs no host capabilities. Its only package dependency is
`verify`, used by the [credit model test](credit_tests.blood). Use
`libraries/capillary` as the Git path with a full revision as described in
the [catalog](../../README.md#add-a-dependency).

```blood
let body = capillary.collect(4)
body.push(b"ab")?
body.push(b"cd")?
let accepted = body.drain()
assert accepted == 4
assert body.drain() == 0
body.finish(.None)?
assert body.sink.complete
assert body.sink.bytes.to_str()? == "abcd"
```

`collect` keeps the accepted bytes in order. A chunk that exceeds the
remaining allowance fails with `Limit` before the consumer sees it. Draining
returns the accepted bytes since the last drain and clears that count.
The total body limit stays in effect. A transport can use the count to
return receive credit on the corresponding stream.

For incremental processing, pass a consumer to `Receiver.new(move sink, limit)`.
Its `accept` method must consume the entire slice synchronously or return
`false` without taking any bytes. Copy any data you need after the call.
The [relay example](body_tests.blood) forwards each slice to a second
receiver before the next slice arrives.

Call `finish(.None)` or transfer an owned `Trailers` value with
`finish(.Some(move tail))`. Trailer fields preserve order, repeated names
and binary values. The byte limit covers body data; the caller bounds
trailer metadata. `cancel()` stops delivery without signalling success.
Limit violations and consumer rejection also cancel the body. After any
terminal outcome, `push`, `finish` and `cancel` fail with `Closed`; any
undrained count is still available. Keep the same sink for the entire body.

See the [HTTP/2 upload](../../examples/upload/README.md) for a caller that
owns the connection and the receiver. Licensed under [MIT](LICENSE).
