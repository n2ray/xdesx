#!/bin/bash
# The panel's ends against the phone display's rounded corners. Run it in the desktop's terminal, or over SSH (it only
# reads the state the app publishes for the panel).
#
# What it asserts, and why each one is a must-have:
#
#   a) the state the app publishes carries the two ends at all: the panel's menu icon (the top-left X) and its bell
#      (top-right) sit in a bar at the very top of the X screen, where a phone's rounded corner cuts in. One broken
#      link (an ignored line, a stale file) and the icons are under the corner again with nothing to see for it.
#   b) the ends are 0 whenever the desktop is not on the phone's own screen: an external monitor, the Mac viewer and
#      the car have no rounded corners, and an inset there would eat panel width for nothing.
#   c) on the phone's own screen the ends stay in proportion to the X screen: the room a corner takes is a few dozen
#      screen pixels, so a value near the screen's width is a wrong unit or the wrong rotation's corner.
#
# What only a human (a screencap from a computer) can judge, as MANUAL: the icons clear both corners in both
# landscape rotations and in portrait. The geometry can be right and the panel still not move by it - the margin is
# applied inside the plugin, which nothing here can see.
#
# It changes nothing.
set -u

state=${XDESX_PANEL_STATE:-run/panel-state}
failures=0
red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
manual() { echo "MANUAL $*"; }
unmet() { # a question the check could not ask: a NOTE by hand, a FAIL in the gate
    note "$*"
    [ "${XDESK_CHECK_GATE:-0}" = 1 ] && fail "unverified: $*"
}
number() { [ -n "$1" ] && [ -z "${1//[0-9]/}" ]; }

if [ ! -r "$state" ]; then
    unmet "no panel state at $state: this area reads the state the desktop publishes, so it needs xdesx running here"
    exit 1
fi

# The last line is the panel's ends in X pixels, the fifth the screen the desktop is on (XdesxPanelState.publish)
ends=$(tail -n 1 "$state")
layout=$(sed -n '5p' "$state")
left= right= extra=
read -r left right extra <<<"$ends" 2>/dev/null || true
if ! number "${left:-}" || ! number "${right:-}" || [ -n "${extra:-}" ]; then
    fail "the panel's ends are not published: the state's last line is '$ends', not two numbers"
else
    pass "the panel's ends are published: $left $right X px, screen '$layout'"
    case "$layout" in
        phone-landscape|phone-portrait|phone-desktop)
            width=$(xwininfo -root 2>/dev/null | sed -n 's/^  Width: \([0-9][0-9]*\).*/\1/p')
            if [ -z "$width" ]; then
                unmet "xwininfo did not answer: the X screen's width is unknown"
            elif [ $((left + right)) -ge $((width / 4)) ]; then
                fail "the ends ask for $left+$right X px of a $width px wide screen: not a corner's worth"
            else
                pass "the ends stay in proportion to the $width px screen"
            fi
            ;;
        *)
            if [ "$left" -eq 0 ] && [ "$right" -eq 0 ]; then
                pass "no rounded corner on '$layout': both ends 0"
            else
                fail "'$layout' is not the phone's own screen, yet it asks for $left+$right X px of corner room"
            fi
            ;;
    esac
fi

manual "the icons clear the corners: screencap the phone's own screen in both landscape rotations and in portrait"
manual "  (adb exec-out screencap -p > corners.png) and look at the top-left X and the top-right bell"

exit $(( failures > 0 ))
