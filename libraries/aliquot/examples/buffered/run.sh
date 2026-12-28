#!/bin/sh
set -eu

cd "$(dirname "$0")/../.."
work=$(mktemp -d "${TMPDIR:-/tmp}/aliquot.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/aliquot" "$work/buffered"
cp ./*.blood "$work/aliquot/"
# The workspace owns the pin and resolves batch globs from its root.
sed -e '/toolchain:/d' -e 's|"\*|"aliquot/*|g' package.blood > "$work/aliquot/package.blood"
cp examples/buffered/*.blood "$work/buffered/"
cat > "$work/workspace.blood" <<'EOF'
Workspace {
    members: ["aliquot", "buffered"]
    toolchain: "0.0.23"
}
EOF

# Compile the documented function itself in the example package.
awk '
    /^<!-- retained-copy -->$/ {
        if (++found != 1 || getline != 1 || $0 != "```blood") exit 1
        code = 1
        next
    }
    code && /^```$/ { code = 0; next }
    code { print }
    END { if (!found || code) exit 1 }
' README.md > "$work/buffered/copy.blood"

cd "$work"
blood test --engine native
blood check
blood lint
blood build aliquot.buffered.main -o ./buffered-example
./buffered-example
