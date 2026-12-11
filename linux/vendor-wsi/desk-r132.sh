#!/bin/bash
# Round 132 - is GPU completion reported too early on the vendor driver?
#
# DXVK 3.x loses the device ~20 s into Townscaper on the phone's vendor driver, every run; 2.6.2 does
# not; Khronos validation above all our layers saw no illegal call and no sync hazard before the loss.
# So the next question is about *when* the driver says the work is done: does the timeline semaphore
# DXVK waits on report completion while the device itself is already gone, and does asking the device
# (vkDeviceWaitIdle) at exactly that point say DEVICE_LOST?
#
# The DLLs in ~/cbt/r132/dxvk-diag are DXVK v3.1.1 built with one diagnostic change (build.sh,
# idle-retire.patch in linux/vendor-wsi/dxvk-diag/): every submit result, every finish-thread wait
# with the timeline values it waited for, the first device loss and where it was seen, and every
# command list reset is one log line prefixed with "xdesx-diag". Two steps, one game launch each:
#
#   d_off    the diagnostic DLLs, DXVK_XDESX_IDLE_RETIRE unset - the logging alone
#   d_on     the same DLLs, DXVK_XDESX_IDLE_RETIRE=1 - the finish thread also takes the device queue
#            lock and calls vkDeviceWaitIdle after a successful timeline wait, before it releases the
#            command list, and logs the result
#
# The comparison is d_off against d_on: same build, same log volume, one extra call. If d_on's
# vkDeviceWaitIdle fails while the wait before it succeeded, the driver reported completion early.
# If it succeeds and the device is still lost later, the loss happens after the retire.
#
#   ll              what the game directory holds now, and the staged diagnostic pair with hashes
#   facts           session, driver, staged versions, screen, the game directory as found
#   d_off | d_on    one step by name
#   all             d_off, then d_on (~8 min: 180 s of game per step, plus Steam restarts)
#
# The verdict of a step is the library's (LOST / NODEV / DEAD / EXITED), with two additions:
# ALIVE is only awarded when DXVK created a device (no "Failed to create Vulkan device" in the log)
# AND the swapchain the log names is the game's 1504x720-odd one - both facts are printed per step -
# and a step whose switch never reached the game's process is NOTREACHED, not a measurement.
#
# The game's own two DLLs are moved to $root/orig and put back by the trap (EXIT INT TERM HUP).
# Nothing outside ~/cbt/r132 is written, except the two DLLs in the game directory, Steam and its log.
set -u

# The script's own directory, not $HOME: the desktop terminal that runs this runs as fake root with
# HOME=/root, and everything this round needs lives beside the script (~/cbt/r132, ~/cbt/r126).
here=$(cd -- "$(dirname -- "$0")" && pwd)
cbt=$(dirname -- "$here")
root_dir=${ROOT:-$here}
export ROOT=$root_dir
export GAME_WAIT=${GAME_WAIT:-180}
export PAINT_C=${PAINT_C:-$cbt/r126/paint.c}
export DESK_LIB=${DESK_LIB:-$cbt/r126/desk-lib.sh}

usage() {
    echo "usage: $0 [ll|facts|d_off|d_on|all]" >&2
    exit 2
}
case "${1:-all}" in
    ll|facts|d_off|d_on|all) ;;
    *) usage ;;
esac

# shellcheck disable=SC1090
. "$DESK_LIB"

diag_dir=$root/dxvk-diag
diag_version=3.1.1-xdesx-diag
# Set before each step: what the log's own "submission queue up" line has to say about the switch.
expect_idle_retire=
# This script must not run a step with the switch on unless it says so - d_off would then be d_on.
unset DXVK_XDESX_IDLE_RETIRE

# The game is 1280x800 with the title screen at 1504x720-odd once the borders are off; "ish" is a
# tolerance of 32 px, and both numbers are printed so a surprising size is visible rather than implied.
swap_close() {
    awk -v s="$1" 'BEGIN {
        split(s, a, "x");
        if (a[1] + 0 > 1472 && a[1] + 0 < 1536 && a[2] + 0 > 688 && a[2] + 0 < 752) exit 0;
        exit 1
    }'
}

step_created_device() {
    ! grep -aq 'Failed to create Vulkan device' "$out/$1.proton.log" 2>/dev/null
}

# The library's verdict, then the facts ALIVE has to be earned with. classify_step runs inside
# run_game right after $out/$step.proton.log is written, so the log is there to be read.
classify_step_lib=$(declare -f classify_step | sed '1s/classify_step/classify_step_lib/')
eval "$classify_step_lib"
classify_step() {
    classify_step_lib "$@"

    local log=$out/$step.proton.log swap=''

    if [ -n "$expect_idle_retire" ]; then
        # A switch step whose own line is not in the game's log measured nothing: the container is a
        # different process tree, so this line is the only proof the variable arrived.
        if ! grep -aq "xdesx-diag .*submission queue up: idle-retire=$expect_idle_retire" "$log" 2>/dev/null; then
            SVERDICT=NOTREACHED
            VERDICT="NOT REACHED - the log has no 'submission queue up: idle-retire=$expect_idle_retire', so the switch did not arrive in the game's process; this step measured nothing (it is d_off again)"
            return 0
        fi
    fi

    [ "$SVERDICT" = ALIVE ] || return 0

    swap=$(grep -ao 'Buffer size: *[0-9]*x[0-9]*' "$log" 2>/dev/null | sed 's/.*: *//' | head -1)
    if ! step_created_device "$step"; then
        SVERDICT=INCONCLUSIVE
        VERDICT="NOT ALIVE - no device loss, but DXVK says 'Failed to create Vulkan device' (${swap:-no} swapchain): nothing rendered, so nothing was measured"
    elif [ -z "$swap" ] || ! swap_close "$swap"; then
        SVERDICT=INCONCLUSIVE
        VERDICT="NOT ALIVE - no device loss, but the swapchain is ${swap:-absent}, not the game's 1504x720-odd one: no picture, so nothing was measured"
    fi
}

# What the diagnostic build wrote, per step: how much, where the loss first appears, the lines that
# led to it (the build keeps its last 32 lines past the throttle as pre-lost[...]), and whether the
# idle-retire call ever failed.
diag_report() {
    local st=$1 log=$out/$1.proton.log
    local n=0 lno='' idle_calls=0 idle_fail=0 swap='' swap_ok=no created=no

    if [ ! -f "$log" ]; then
        log "    no log at $log - nothing to read"
        return 0
    fi

    step_created_device "$st" && created=yes
    swap=$(grep -ao 'Buffer size: *[0-9]*x[0-9]*' "$log" 2>/dev/null | sed 's/.*: *//' | head -1)
    [ -n "$swap" ] && swap_close "$swap" && swap_ok=yes
    n=$(grep -ac 'xdesx-diag' "$log" 2>/dev/null || true)
    : "${n:=0}"

    {
        echo "=== $st: what the diagnostic build wrote"
        echo "version line    $(grep -a 'DXVK: v' "$log" 2>/dev/null | sed 's/.*DXVK: //' | sort -u | tr '\n' ' ')"
        echo "switch          $(grep -a 'xdesx-diag .*submission queue up' "$log" 2>/dev/null | sed 's/.*submission queue up: //' | sort -u | tr '\n' ' ')"
        echo "device created  $created$([ "$created" = no ] && echo " - DXVK said 'Failed to create Vulkan device'")"
        echo "swapchain       ${swap:-<none>} - the game's 1504x720-odd one: $swap_ok"
        echo "xdesx-diag      $n line(s)"
    } | tee -a "$summary"

    [ "$n" -gt 0 ] && log "    first xdesx-diag line: $(grep -a -m1 'xdesx-diag' "$log" | cut -c1-160)"

    idle_calls=$(grep -ac 'xdesx-diag .*idle-retire vkDeviceWaitIdle' "$log" 2>/dev/null || true)
    idle_fail=$(grep -a 'xdesx-diag .*idle-retire vkDeviceWaitIdle' "$log" 2>/dev/null | grep -avc 'result=0' || true)
    : "${idle_calls:=0}"
    : "${idle_fail:=0}"
    log "    idle-retire vkDeviceWaitIdle: $idle_calls call(s), $idle_fail failed"
    if [ "$idle_fail" -gt 0 ]; then
        grep -a 'xdesx-diag .*idle-retire vkDeviceWaitIdle' "$log" | grep -av 'result=0' |
            head -3 | cut -c1-220 | sed 's/^/      /' | tee -a "$summary"
    fi

    lno=$(grep -an 'xdesx-diag .*DEVICE_LOST' "$log" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "${lno:-}" ] || lno=$(grep -an -m1 'VK_ERROR_DEVICE_LOST' "$log" 2>/dev/null | cut -d: -f1)
    if [ -n "${lno:-}" ]; then
        {
            echo "the first device loss (log line $lno):"
            sed -n "${lno}p" "$log" | cut -c1-220 | sed 's/^/  /'
            echo "the 20 xdesx-diag lines before it:"
        } | tee -a "$summary"
        head -n $((lno - 1)) "$log" | grep -a 'xdesx-diag' |
            tail -20 | cut -c1-220 | sed 's/^/  /' | tee -a "$summary"
    else
        log "    no device loss in the log"
    fi
}

place_diag() {
    local f
    for f in d3d11.dll dxgi.dll; do
        [ -f "$diag_dir/$f" ] || { log "STOP: $diag_dir/$f is missing - the two DLLs of this round go there"; return 1; }
    done
    place_version diag
}

d_off() {
    take_orig || { result d_off "STOP - the game directory is not in the state this run expects"; return 0; }
    WANT_VERSION=$diag_version
    place_diag || { result d_off "STOP - the diagnostic DLLs are not staged in $diag_dir"; return 0; }
    expect_idle_retire=0
    run_step d_off "our DXVK $diag_version, diagnostic logging, DXVK_XDESX_IDLE_RETIRE unset"
    diag_report d_off
}

d_on() {
    take_orig || { result d_on "STOP - the game directory is not in the state this run expects"; return 0; }
    WANT_VERSION=$diag_version
    place_diag || { result d_on "STOP - the diagnostic DLLs are not staged in $diag_dir"; return 0; }
    expect_idle_retire=1
    run_step d_on "our DXVK $diag_version, DXVK_XDESX_IDLE_RETIRE=1 (vkDeviceWaitIdle in the finish thread)" \
        DXVK_XDESX_IDLE_RETIRE=1
    diag_report d_on
}

mkdir -p "$out" || exit 1
: >"$summary"

vendor_session || { echo "not a vendor session - switch to the Qualcomm driver first" >&2; exit 1; }

case "${1:-all}" in
    ll)     ll ;;
    facts)  facts ;;
    d_off)  need_display d_off && build_paint && d_off ;;
    d_on)   need_display d_on && build_paint && d_on ;;
    all)
        need_display all && build_paint || exit 1
        v_off= v_on=
        d_off; v_off=$SVERDICT
        d_on;  v_on=$SVERDICT
        {
            echo
            echo "=== round 132, the two steps (switch each step's log reports)"
            printf '  %-6s %-13s %s\n' d_off "${v_off:-?}" \
                "$(grep -a -m1 'xdesx-diag .*submission queue up' "$out/d_off.proton.log" 2>/dev/null | sed 's/.*submission queue up: //')"
            printf '  %-6s %-13s %s\n' d_on "${v_on:-?}" \
                "$(grep -a -m1 'xdesx-diag .*submission queue up' "$out/d_on.proton.log" 2>/dev/null | sed 's/.*submission queue up: //')"
        } | tee -a "$summary"
        ;;
esac
log "done: $summary"
echo done
