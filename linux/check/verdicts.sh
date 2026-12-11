# The two files a gate run's evidence goes into, and the one lookup that reads them.
#
# Sourced by all.sh (in the desktop's terminal) and by host.sh (on the computer with the cable), so the two places
# that decide what a MANUAL item is worth cannot drift apart: one format here, no parsing anywhere else.
#
#   gate-signoff   the owner's word:  <area> <item-key> <date> <beta>     ("a human judged this item")
#   host-report    host.sh's reads:   <key> PASS|FAIL|NOTE <date> <beta>  ("this item was read on the phone")
#
# Both are for one beta: a line names the version it was written for, and a run counts a line only when its own beta
# (XDESX_BETA, or --beta) is that version. A new beta therefore needs the items whose area changed signed again, and
# the old lines stay in the file as the record of what was judged when.
#
# An item's key is "<area>/<item>", the first word of its MANUAL line: `MANUAL corners/ends …` is signed in the file
# as `corners ends <date> <beta>`.
gate_dir=${XDESX_GATE_DIR:-${XDG_CONFIG_HOME:-$HOME/.config}/xdesx}
gate_signoff=$gate_dir/gate-signoff
gate_host=$gate_dir/host-report
gate_beta=${XDESX_BETA:-}

# What this beta knows about <key> from host.sh's last run - PASS, FAIL or NOTE, nothing when it did not look.
gate_host_verdict() {
    [ -n "$gate_beta" ] || return 0
    awk -v k="$1" -v b="$gate_beta" '$1 == k && $NF == b { v = $2 } END { if (v) print v }' "$gate_host" 2>/dev/null
}

# gate_verdict <key>: the one word that decides an item - FAIL, SIGNED, PASS, NOTE, or nothing at all.
# A failed read is never signed away: a human's word says "I looked", not "the phone passes".
# `signed=` is empty, not merely declared: all.sh sources this file under set -u, and bash 5 reads a declared-but-
# never-assigned local as an unbound variable (bash 3 does not, which is why a Mac hid this for a beta).
gate_verdict() {
    local host signed=
    host=$(gate_host_verdict "$1")
    case $host in FAIL) echo FAIL; return 0 ;; esac
    if [ -n "$gate_beta" ] && [ -r "$gate_signoff" ] &&
            awk -v k="$1" -v b="$gate_beta" '$1 "/" $2 == k && $NF == b { found = 1 } END { exit !found }' "$gate_signoff"; then
        signed=SIGNED
    fi
    if [ -n "$signed" ]; then echo SIGNED; return 0; fi
    [ -n "$host" ] && echo "$host"
}
