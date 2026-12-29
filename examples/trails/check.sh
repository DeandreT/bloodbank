#!/usr/bin/env bash
set -e
TRAILS_SHELL=bash "$1" > ramble.bash
source ./ramble.bash

expect_reply() {
    local expected=$1
    shift
    COMP_WORDS=(ramble "$@")
    COMP_CWORD=$((${#COMP_WORDS[@]} - 1))
    COMP_LINE="${COMP_WORDS[*]}"
    COMP_POINT=${#COMP_LINE}
    COMPREPLY=()
    # The last candidate can be a nonmatch even when an earlier one matched.
    _ramble_complete || [[ $? == 1 ]]
    if [[ ${#COMPREPLY[@]} != 1 || ${COMPREPLY[0]} != "$expected" ]]; then
        printf 'Expected %q for %q, got %d replies\n' "$expected" "$COMP_LINE" "${#COMPREPLY[@]}" >&2
        return 1
    fi
}

expect_reply 'cedar\ ridge' --trail 'cedar\ r'
expect_reply 'cedar\ grove' --trail 'cedar g'
expect_reply 'fern' --trail fe
expect_reply 'fir\*' --trail 'fir*'
expect_reply "owl\\'s\\ nest" --trail owl
expect_reply 'lake\ west' --trail 'cedar\ ridge' 'lake\ w'

TRAILS_SHELL=fish "$1" > atlasbook.fish
if command -v fish >/dev/null; then
    fish --no-config "${BASH_SOURCE[0]%/*}/check.fish"
fi
