# Route a parcel scan back to its own log

The conveyor polls a scanner task. Its `Inbox` accepts scanner failures and
keeps one owned snapshot. After `close_with_target` returns the inbox, the
application installs the scanner's counter for `project`, then resumes
logging to the conveyor. Both counters run in memory without host grants.

`accepts` decides whether `poll_report` builds the label field. The target
reports a successful handoff when it stores the snapshot. During projection,
the counter skips the Info span (`filtered == 1`) and checks the Error
event's target in `emit`. `delivery.emitted` means the event reached that
method, even if the counter ignored it.

Run with Bash and Blood 0.0.27 from the repository root:

```bash
(
  set -eu
  work=$(mktemp -d)
  trap 'rm -rf -- "$work"' EXIT
  cp -R examples/venogram/{scanner,workspace.blood} libraries/venogram "$work/"
  cd "$work"
  sed -i '/toolchain:/d' venogram/package.blood
  blood test scanner/main_tests.blood --engine native
  blood build scanner.main -o ./scan-demo
  ./scan-demo
)
```

The [program](scanner/main.blood) exits silently after checking one scanner
event and two conveyor events. The [tests](scanner/main_tests.blood) check
early rejection and a destination that ignores an already captured event.
