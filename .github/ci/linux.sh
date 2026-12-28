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
archive=blood-0.0.23-linux-x86_64.tar.gz
digest=22bc7b4896607dfc0d69dab91db54416b94367b81646e77d12054f682866ec9a
curl -q -fsSL --proto '=https' --proto-redir '=https' --retry 3 \
    "https://github.com/anomalyco/blood/releases/download/v0.0.23/$archive" -o "$work/$archive"
echo "$digest  $work/$archive" | sha256sum -c -
tar -xzf "$work/$archive" -C "$work/tool"
export PATH="$work/tool:$PATH"
test -s "$work/tool/std-store/sysroot.k2"
version=$(blood --version)
echo "$version"
test "$version" = 'blood 0.0.23 (#304e45c1, store vintage #ce5d0f30)'
clang --version
python3 .github/ci/check.py
