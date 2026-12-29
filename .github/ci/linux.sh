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
archive=blood-0.0.26-linux-x86_64.tar.gz
digest=48d8559540831112ae35d5699db990eec5176566eee8e3ac29505fd34e62c1e6
curl -q -fsSL --proto '=https' --proto-redir '=https' --retry 3 \
    "https://github.com/anomalyco/blood/releases/download/v0.0.26/$archive" -o "$work/$archive"
test "$(stat -c %s "$work/$archive")" = 144212448
echo "$digest  $work/$archive" | sha256sum -c -
tar -xzf "$work/$archive" -C "$work/tool"
(
    cd "$work/tool"
    sha256sum -c <<'SUMS'
f6f1c44da629d35f7fc79dfb3fe16bbc4ed8aaeaba0877659229b579e2413f40  blood
20cb6ff2bc0701e208424acc598615955917a9f5d0e2bec102db88945e90a587  std-store/sysroot.k2
SUMS
    cd std-store
    # Hash the checksum list in relative path order, without a leading ./.
    store=$(find . -type f -printf '%P\0' | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum)
    test "${store%% *}" = 593e87dfe22704c5e702fcdb566e07bb5adda6f3e0dc105868c651f576149681
)
export PATH="$work/tool:$PATH"
version=$(blood --version)
echo "$version"
test "$version" = 'blood 0.0.26 (#9278c48e, store vintage #33f2e756)'
clang --version
python3 .github/ci/check.py
