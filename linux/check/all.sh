#!/bin/bash
# The 1.0 acceptance suite as one command, in the desktop's own terminal.
#
#   linux/check/all.sh                          # every area, one after the other, one table at the end
#   XDESK_CHECK_TIMEOUT=900 linux/check/all.sh  # seconds per area (400 by default)
#
# The areas, in this order: the two browsers headless, the microphone and the cameras as the browsers see them, the
# display, the phone's video decode, the network, storage,
# input, devices, Burrow, audio, the lifecycle's guest-side items, and Steam. Each area is the check script that owns it, run
# the way it runs by hand, under a timeout; its output is printed as it comes and kept in full in
# ~/xdesk-check-<time>.log. The table at the end names each area, PASS or FAIL, and the first FAIL line of a failing
# area — the line to read first. Exit status is 0 only when every area passed; a timeout counts as FAIL.
#
# It changes state on purpose, like the checks it runs: it starts and kills the desktop, presses the power button. It
# needs a display for some of them, which is why it runs in the desktop's terminal, not over SSH.
set -u

root=$(cd "$(dirname "$0")/.." && pwd)   # linux/: the checks run from here, as they do by hand
limit=${XDESK_CHECK_TIMEOUT:-400}
log=$HOME/xdesk-check-$(date +%Y%m%d-%H%M%S).log
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
rows=()
fails=0

say() { printf '%s\n' "$@" | tee -a "$log"; }

# area <name> <command...>: run it under the timeout, its output live in the log and on the screen, one table row
area() {
    local name=$1 out rc first
    shift
    out=$work/${name//[^a-z0-9]/_}.out
    printf '\n######## %s (%ss at most)\n' "$name" "$limit" | tee -a "$log"
    timeout "$limit" "$@" </dev/null 2>&1 | tee -a "$log" | tee "$out"
    rc=${PIPESTATUS[0]}
    first=$(sed 's/\x1b\[[0-9;]*m//g' "$out" | grep -m1 -E '^FAIL')
    if [ "$rc" -eq 124 ]; then
        first="no verdict in ${limit}s: the check was killed"
    elif [ -z "$first" ] && [ "$rc" -ne 0 ]; then
        first=$(sed 's/\x1b\[[0-9;]*m//g' "$out" | grep -v '^[[:space:]]*$' | tail -1)
    fi
    if [ "$rc" -eq 0 ] && [ -z "$first" ]; then
        rows+=("$(printf '%-10s %-4s %s' "$name" PASS '')")
    else
        rows+=("$(printf '%-10s %-4s %s' "$name" FAIL "${first:0:100} (exit $rc)")")
        fails=$((fails + 1))
    fi
}

cd "$root" || exit 2
say "xdesk 1.0 acceptance, $(date)"
say "log: $log"

area browsers bash check/browsers-check.sh
area media bash check/media-check.sh
area display bash check/display-check.sh
area video bash hwvideo/phone-check.sh
area network bash check/network-check.sh
area storage bash check/storage-check.sh
area input bash check/input-check.sh
area devices bash check/devices-check.sh
area burrow bash check/burrow-check.sh
area audio bash check/audio-check.sh
area lifecycle bash check/lifecycle-check.sh --guest
area steam bash check/steam-check.sh

echo
say "$(printf '%-10s %-4s %s' check result 'first FAIL')"
say "${rows[@]}"
if [ "$fails" -eq 0 ]; then
    say ""
    say "PASS — every area of the 1.0 bar held."
    exit 0
fi
say ""
say "FAIL — $fails of ${#rows[@]} areas did not hold (full log: $log)."
exit 1
