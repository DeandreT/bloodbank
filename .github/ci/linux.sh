#!/usr/bin/env bash
set -euo pipefail

work=$(mktemp -d "${RUNNER_TEMP:?}/blood.XXXXXXXX")
cleanup() {
    # The release ships a read-only standard library.
    chmod -R u+w "$work"
    rm -rf -- "$work"
    echo "Removed temporary toolchain, caches, stores and binaries."
}
trap cleanup EXIT
trap 'exit 1' INT TERM

export HOME="$work/home" XDG_CACHE_HOME="$work/cache" TMPDIR="$work/tmp"
export BLOOD_TOOLCHAIN_AUTO=0 BLOOD_NO_VERDICT_CACHE=1 GIT_TERMINAL_PROMPT=0
mkdir "$HOME" "$XDG_CACHE_HOME" "$TMPDIR" "$work/tool"
archive=blood-0.0.27-linux-x86_64.tar.gz
digest=cf8ed8424b7a6bf28425c3464ba9f4d4c005bd0a3c424a14df612ece0e28878a
curl -q -fsSL --proto '=https' --proto-redir '=https' --retry 3 \
    "https://github.com/anomalyco/blood/releases/download/v0.0.27/$archive" -o "$work/$archive"
test "$(stat -c %s "$work/$archive")" = 149756344
echo "$digest  $work/$archive" | sha256sum -c -
tar -xzf "$work/$archive" -C "$work/tool"
(
    cd "$work/tool"
    sha256sum -c <<'SUMS'
56875836675404255cedcf0958773d954955e3f8b75611410aecd569285cbf6f  blood
86e1cf62295ce6d7ebfb5ae54f04c18ad73e7d9dc37600717b48695cef56d883  std-store/sysroot.k2
SUMS
    cd std-store
    # Hash the checksum list in relative path order, without a leading ./.
    store=$(find . -type f -printf '%P\0' | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum)
    test "${store%% *}" = 5bc8f3af593b452ddb5e23c41864840a855e3061bb5a35d7caf88274f5ec615f
)
export PATH="$work/tool:$PATH"
version=$(blood --version)
echo "$version"
test "$version" = 'blood 0.0.27 (#b574eb11, store vintage #b6a0044a)'
clang --version
python3 .github/ci/check.py
