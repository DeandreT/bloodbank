# Serum

Serum maps decoded message identifiers to ordinary delivery metadata.
It uses Blood 0.0.26 with no dependencies or host capabilities.

## Map decoded fields

Run `blood test envelope_tests.blood -k "map decoded fields"` from this
directory to run the example in `envelope_tests.blood`.

```blood
namespace serum

test "map decoded fields" {
    let fields = Fields {
        kind: .Ordinary
        correlation: .Some("batch-42")
        causation: .Some("scan-8")
    }
    let item = delivery(fields)?
    assert item.correlation == .Some("batch-42")
    assert item.causation == .Some("scan-8")
    assert item.parent == .Some("scan-8")
    assert fields.parent.is_none()
}
```

From another package, use `serum.Fields` and `serum.delivery(fields)?`.
The result owns its identifiers. Correlation and causation retain their
exact text. An explicit parent always wins, including `.Some("")`.
Only `.None` falls back to causation. If both are absent, the parent
stays absent.

The caller decodes and classifies each message. Choose `.Ordinary` for
ordinary deliveries. Route supported RPC controls separately. For
`.RpcControl`, `delivery` fails with `.UnsupportedRpcControl` before
constructing a delivery. Propagate that failure with `?` before calling
the ordinary handler. Serum performs no transport, scheduling or storage.
