#!/bin/bash
# The panel's ends against the phone display's rounded corners. Run it in the desktop's terminal (the X server of the
# session is bound into that session only, so over SSH there is no display).
#
# What it asserts, and why each one is a must-have:
#
#   a) the panel window of the session is a dock at the very top of the X screen and as wide as the screen: that is
#      the geometry a phone's rounded corner cuts into, and the reason the panel's ends exist at all. A session whose
#      panel is elsewhere, or narrower, cannot be clearing a corner over an icon.
#   b) the X screen the ends are measured in: its width and height, and the output whose rotation decides which
#      corners are over the panel, printed so that the ends below can be read against them.
#
# What the guest cannot see, and why it stays an item of its own: the ends themselves. The app publishes them in
# files/xd/run/panel-state -- its own private directory beside the runtime, not inside the guest -- and applies them
# inside the panel's plugin, so neither the file nor the result is in the X server. It logs them when they change
# ("panel ends L/R X px", read on the phone as corners/ends by linux/check/host.sh) and a screencap shows the icons
# (corners/icons, a human's). Both are MANUAL here, with the key all.sh answers them by.
#
# It changes nothing.
set -u

failures=0
red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
manual() { echo "MANUAL $*"; }
unmet() { # a question the check could not ask: a NOTE by hand, a FAIL in the gate
    note "$*"
    [ "${XDESX_CHECK_GATE:-0}" = 1 ] && fail "unverified: $*"
}

if [ -z "${DISPLAY:-}" ]; then
    echo "${red}FAIL${plain} no DISPLAY: run this in the desktop's own terminal"; exit 1
fi
xwininfo -root >/dev/null 2>&1 || { echo "${red}FAIL${plain} the X display $DISPLAY does not answer"; exit 1; }

root=$(xwininfo -root 2>/dev/null)
width=$(printf '%s\n' "$root" | sed -n 's/^ *Width: \([0-9][0-9]*\)$/\1/p')
height=$(printf '%s\n' "$root" | sed -n 's/^ *Height: \([0-9][0-9]*\)$/\1/p')
if [ -n "$width" ] && [ -n "$height" ]; then
    pass "b) the X screen the ends are measured in: $width x $height"
else
    unmet "b) xwininfo did not give the X screen's size"
fi

# The output's rotation: the phone's own screen keeps its corners in both landscape rotations (xrandr's own line).
if command -v xrandr >/dev/null 2>&1; then
    outputs=$(xrandr --current 2>/dev/null | grep -E '^[^ ]+ connected' | sed 's/  */ /g' | tr '\n' ';')
    [ -n "$outputs" ] && pass "b) the connected output(s): ${outputs%;}" ||
        unmet "b) xrandr lists no connected output: the rotation the corners depend on is unknown"
else
    unmet "b) xrandr is missing (sudo apt install x11-xserver-utils)"
fi

# a) the panel: xfce4-panel's own window in the window tree, with the geometry the tree prints beside it. Its
# plugins are windows too, so the widest of its windows is the panel itself.
geometry=$(xwininfo -root -tree 2>/dev/null | grep -Ei '\("xfce4-panel"|"xdesx[a-z-]*panel"' | awk '
    {
        for (f = 1; f <= NF; f++)
            if ($f ~ /^[0-9]+x[0-9]+\+[-0-9]+\+[-0-9]+$/) {
                split($f, p, /[x+]/)
                if (p[1] + 0 > w) { w = p[1] + 0; h = p[2] + 0; x = p[3] + 0; y = p[4] + 0 }
            }
    }
    END { if (w) printf "%d %d %d %d\n", w, h, x, y }')
if [ -z "$geometry" ]; then
    unmet "a) no window of xfce4-panel in the X window list: the panel the ends are for is not there"
else
    read -r panel_width panel_height panel_x panel_y <<<"$geometry"
    pass "a) the panel window is there: ${panel_width}x${panel_height}+${panel_x}+${panel_y}"
    if [ "$panel_y" -le 8 ]; then
        pass "a) it sits at the top of the screen (y=$panel_y), where a phone's rounded corners are"
    else
        fail "a) the panel is at y=$panel_y, not at the top of the screen: no corner reaches it and its ends are moot"
    fi
    if [ -n "$width" ] && [ $((panel_width * 100)) -ge $((width * 95)) ]; then
        pass "a) it spans the screen: $panel_width of $width px wide"
    elif [ -n "$width" ]; then
        fail "a) the panel is $panel_width of $width px wide: too narrow for an end to be a corner's"
    fi
fi

manual corners/ends "the ends the app publishes (logcat -d | grep 'panel ends'): 0 for an end with no corner over" \
    "it, a few dozen X px at most on the phone's screen - a value near its width is a wrong unit or a wrong rotation"
manual corners/icons "the icons clear the corners: screencap the phone's own screen in both landscape rotations and in" \
    "portrait (adb exec-out screencap -p) and look at the top-left X and the top-right bell"

exit $(( failures > 0 ))
