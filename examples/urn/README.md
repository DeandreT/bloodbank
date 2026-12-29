# Parse a UUID from a URN and network bytes

Run [the example](urn_tests.blood) from the repository root with Blood 0.0.26.
It stages the four Antigen source files that define identifiers, text, fields
and the nonzero constraint. Both packages and the dependency grant use
`caps: []`. The example needs no generator, clock or random source.

```sh
(
    set -eu
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    mkdir "$work/antigen" "$work/urn"
    for file in id text field non_nil; do
        cp "libraries/antigen/$file.blood" "$work/antigen/"
    done
    cp examples/urn/urn_tests.blood "$work/urn/"
    cd "$work"
    echo 'Workspace { toolchain: "0.0.26", members: ["antigen", "urn"] }' > workspace.blood
    echo 'Package { name: "antigen", src: ".", caps: [] }' > antigen/package.blood
    cat > urn/package.blood <<'EOF'
Package {
    name: "urn"
    src: "."
    caps: []
    deps: [Dep { name: "antigen", source: .Path { path: "../antigen" }, caps: [] }]
}
EOF
    blood check
    blood test --engine native urn/urn_tests.blood
    blood lint
)
```

The strict parsers require `urn:uuid:` but accept mixed-case hex digits.
Compare the sixteen bytes with the printed hex pairs from left to right.
An all-zero UUID parses successfully before `NonNil` rejects it. A bad hex
digit and a fifteen-byte field fail earlier, with `Digit` and `Length`.
