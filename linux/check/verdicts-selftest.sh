#!/bin/bash
# What verdicts.sh answers for one MANUAL item, in the three states a gate run finds it. It needs no phone and no
# display, and it reads none of the owner's files: the gate directory is a temporary one of its own.
#
#   no sign-off file          nothing - the item is still a human's
#   one line for this beta    SIGNED
#   a line for another beta    nothing - a judgement is for one build
#
# Every lookup runs under set -u, as all.sh runs it: a word printed on stderr is the failure this file exists for (a
# declared-but-unassigned local is an unbound variable in bash 5), so stderr is asserted empty as well as the word.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
beta=0.3.8-beta.51
dir=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-verdicts.XXXXXX")
trap 'rm -rf "$dir"' EXIT
off=$dir/gate-signoff
failures=0

pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; failures=$((failures + 1)); }

answer=; noise=
ask() {   # $1 key: gate_verdict's answer, and what verdicts.sh said on stderr while answering
    answer=$( ( set -u; XDESX_GATE_DIR=$dir XDESX_BETA=$beta . "$root/check/verdicts.sh"; gate_verdict "$1" ) 2>"$dir/stderr" )
    noise=$(cat "$dir/stderr")
}
check() {   # $1 what the run looks like, $2 the word it must answer ("" for nothing at all)
    if [ -n "$noise" ]; then
        fail "$1: verdicts.sh printed on stderr: $(printf '%s\n' "$noise" | head -1)"
    elif [ "$answer" = "$2" ]; then
        pass "$1: $( [ -n "$2" ] && echo "$2" || echo "nothing at all" )"
    else
        fail "$1: answered '$answer', wanted '$2'"
    fi
}

echo "verdicts.sh, beta $beta, gate dir $dir"

rm -f "$off"
ask corners/ends
check "no sign-off file" ""

printf 'corners ends 2026-12-11 %s\n' "$beta" >"$off"
ask corners/ends
check "a line for $beta" SIGNED

printf 'corners ends 2026-12-10 0.3.8-beta.50\n' >"$off"
ask corners/ends
check "a line for another beta" ""

echo
if [ "$failures" -eq 0 ]; then
    echo "All checks passed."
else
    echo "$failures check(s) failed."
fi
exit "$failures"
