# Select a reports host without changing the port

The catalog app accepts a domain followed by the exact label `:reports`.
`Url.set_host` rejects `new.example:reports` and leaves the page unchanged.
The [app](catalog/main.blood) checks the suffix, requires nonempty labels
of lowercase ASCII letters and digits, and uses `porta.parse_host` to
confirm the domain round-trips unchanged. It passes only that domain to
`set_host`. The label never selects a port or triggers a lookup.

Run from the repository root with Bash and Blood 0.0.27. The temporary
workspace grants standard output to the app. If the local Porta manifest
declares `.Net`, the staged app and its dependency grant must include it too.

```bash
(
  set -eu
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT
  cp -R examples/porta/{catalog,workspace.blood} libraries/porta "$work/"
  cd "$work"
  sed -i '/toolchain:/d' porta/package.blood
  if grep -Fq '.Net' porta/package.blood; then
    sed -i 's/\.Stdio/.Stdio, .Net/; s/caps: \[\]/caps: [.Net]/' catalog/package.blood
  fi
  blood test catalog/main_tests.blood
  blood build catalog.main -o ./catalog-demo
  ./catalog-demo
)
```

The program prints:

```text
https://new.example:8443/a%2Fb?tag=a+b&tag=%2B#top
```

The [regression](catalog/main_tests.blood) checks both decoded tags and
the entire URL after each rejected target.
