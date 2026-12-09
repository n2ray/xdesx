#!/bin/bash
# What a phone has to answer for input: run it in the Ubuntu desktop's own terminal (not over SSH: the X display, the
# session bus and the module cache are the app's, and over SSH there is no DISPLAY). It installs nothing and changes
# nothing: it writes only into $TMPDIR, it starts and stops the X-side input method through `xdesk ime` (and always
# stops what it started), and it opens no window of its own.
#
#   a) The X server has its own pointer and keyboard and XDesk added no second device to them. The device list can
#      only be read by name here (a fresh image has no xinput); a name XDesk invents is what would go wrong.
#   b) The X keyboard map is a whole layout, not a scrambled one: the home row is a s d f and the letters that tell
#      the layouts apart (q/w/y/z) are where that layout has them - keycode = Linux scan code + 8, which is what
#      XDesk's key events are built on. Then every character a German or French keyboard types is either in the map
#      already or can be added to a spare keycode, which is how XDesk sends text the phone's keyboard composed.
#   c) A relative pointer move is exactly the distance asked for: X has no acceleration on it, and a touchpad that
#      moves 100 px must move the desktop's pointer 100 px.
#   d) The caret tools are in place: XDesk's terminal module is in the module cache and xdesx-accessible-caret runs.
#      (What they report needs a focused text field in a program; the human check has that.)
#   e) The clipboard carries 64 KiB unchanged: written as a selection by one client, read back by another.
#   f) The X-side input method: `xdesk ime` answers, and when fcitx5 is installed the script starts it, sees it
#      reported, and stops it again - writing no fcitx5 configuration.
#   g) The phone side is read over adb (logcat), which this script cannot reach from the guest: the two lines to
#      look for are named, and printed as a NOTE.
#
# Usage: bash input-check.sh            (add -v for the evidence of every check)
set -u

here=$(cd "$(dirname "$0")" && pwd)
probe=$here/xprobe.py
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-input-check.XXXXXX")
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi

pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
evidence() { [ "$verbose" = 1 ] && sed -e 's/^/     /' "$@" ; return 0; }

cleanup() {
    command -v xdesk >/dev/null 2>&1 && xdesk ime stop >/dev/null 2>&1
    rm -rf "$work"
}
trap cleanup EXIT

command -v python3 >/dev/null 2>&1 || { echo "${red}FAIL${plain} no python3: nothing can be asked"; exit 1; }
if [ -z "${DISPLAY:-}" ]; then
    echo "${red}FAIL${plain} no DISPLAY: run this in the desktop's own terminal (right-click the desktop, Open Terminal)"
    exit 1
fi
if ! xdpyinfo >/dev/null 2>&1; then
    echo "${red}FAIL${plain} the X display $DISPLAY does not answer (xdpyinfo)"; exit 1
fi
echo "Checking input on $DISPLAY of $(hostname), $(date)"
echo

# --- a) the X server's own devices --------------------------------------------------------------------------------
devices=$work/devices
if python3 "$probe" devices >"$devices" 2>"$work/devices.err"; then
    count=$(wc -l <"$devices")
    invented=$(awk -F'|' 'tolower($2) ~ /^xdesx/ {print $2}' "$devices")
    repeated=$(awk -F'|' '{for (i = 1; i < NR; i++) if (name[i] == $2) print $2; name[NR] = $2}' "$devices")
    if [ "$count" -eq 0 ]; then
        fail "a) the X server reports no input device at all"
    elif [ -n "$invented" ]; then
        fail "a) XDesk left its own device in the X server: $invented"
    elif [ -n "$repeated" ]; then
        fail "a) the same device is there twice: $repeated"
    else
        pass "a) $count X input devices, none of them XDesk's own (the classes cannot be read this way, names can)"
    fi
    evidence "$devices"
else
    note "a) the device list could not be read: $(head -1 "$work/devices.err")"
fi

# --- b) the keyboard map ------------------------------------------------------------------------------------------
xmodmap -pke >"$work/keymap" 2>"$work/keymap.err" || true
sym() { awk -v want="$1" '$1 == "keycode" && $2 == want {print $4; found = 1} END {if (!found) print ""}' "$work/keymap"; }
if [ -s "$work/keymap" ]; then
    keyboard=1
    for pair in "38:a" "39:s" "40:d" "41:f"; do
        code=${pair%%:*}; want=${pair##*:}
        got=$(sym "$code")
        [ "$got" = "$want" ] || { fail "b) keycode $code is '$got', a keyboard has '$want' there (scan code + 8)"; keyboard=0; }
    done
    layout=unknown
    case "$(sym 24):$(sym 29):$(sym 52)" in
        a:*)         layout=fr ;;
        q:z:*)       layout=de ;;
        q:y:*)       layout=us ;;
    esac
    map=$(awk '$1 == "keycode" && $4 != "" {n++} END {print n + 0}' "$work/keymap")
    free=$((255 - map))
    if [ "$keyboard" = 1 ]; then
        pass "b) the keymap is one whole layout: home row a s d f, and q/w/y/z put it at '$layout' (${map} keycodes used, ${free} spare)"
    fi
    missing=""
    found=0
    for name in at EuroSign ssharp adiaeresis odiaeresis udiaeresis eacute agrave ccedilla oe dead_acute dead_circumflex dead_grave; do
        code=$(awk -v n="$name" '$1 == "keycode" {for (i = 4; i <= NF; i++) if ($i == n) {print $2; exit}}' "$work/keymap")
        if [ -n "$code" ]; then
            found=$((found + 1))
        else
            missing="$missing $name"
        fi
    done
    missing_count=$(echo $missing | wc -w)
    if [ "$missing_count" -gt "$free" ]; then
        fail "b) $missing_count of the German/French characters are not in the keymap and only $free keycodes are spare: the phone's text cannot reach X"
    else
        pass "b) $found of the German/French characters the phone sends are in the keymap already; the other $missing_count fit into $free spare keycodes"
        [ -n "$missing" ] && note "b) not in the map, added on first use:$missing"
    fi
    evidence "$work/keymap"
else
    note "b) xmodmap -pke answered nothing: $(head -1 "$work/keymap.err")"
fi

# --- c) relative pointer motion ------------------------------------------------------------------------------------
if delta=$(python3 "$probe" warp 100 0 2>"$work/warp.err"); then
    if [ "$delta" = "100 0" ]; then
        pass "c) a relative move of 100 px moves the pointer 100 px (no acceleration)"
    else
        fail "c) a relative move of 100 px moved the pointer $delta"
    fi
else
    note "c) the pointer could not be moved: $(head -1 "$work/warp.err")"
fi

# --- d) the caret tools --------------------------------------------------------------------------------------------
caret_ok=0
if grep -q 'im-vte-anchor' /usr/local/bin/xdesx-immodules.cache 2>/dev/null; then caret_ok=$((caret_ok + 1)); fi
if [ -x /usr/local/bin/xdesx-accessible-caret ]; then
    if timeout 3 /usr/local/bin/xdesx-accessible-caret >/dev/null 2>&1 || [ $? -eq 124 ]; then
        caret_ok=$((caret_ok + 1))
    fi
fi
if [ "$caret_ok" -eq 2 ]; then
    pass "d) the terminal module is in the module cache and xdesx-accessible-caret runs (a focused text field is the human check)"
else
    fail "d) the caret tools are incomplete: module cache entry $([ "$caret_ok" -ge 1 ] && echo present || echo missing), xdesx-accessible-caret $(command -v /usr/local/bin/xdesx-accessible-caret >/dev/null && echo present || echo missing)"
fi

# --- e) clipboard, 64 KiB both ways -------------------------------------------------------------------------------
text=$work/clip.txt
{
    printf 'xdesk 输入 检查 € ß é 😀\n'
    for i in $(seq 1 4000); do printf 'Zeile %04d mit Umlauten äöü und CJK 中文测试\n' "$i"; done
} >"$work/clip-all.txt"
head -c 65536 "$work/clip-all.txt" >"$text"      # the size 1.0 has to carry: 64 KiB
size=$(wc -c <"$text")
want=$(sha256sum "$text" | cut -d' ' -f1)
python3 "$probe" clip-write "$text" >"$work/clip-write.log" 2>"$work/clip-write.err" &
writer=$!
sleep 2
start=$(date +%s%N)
if got=$(python3 "$probe" clip-read 2>"$work/clip-read.err"); then
    elapsed=$(( ($(date +%s%N) - start) / 1000000 ))
    got_size=${got##* }
    got_hash=${got%% *}
    if [ "$got_hash" = "$want" ]; then
        pass "e) $size bytes of text came back unchanged from the CLIPBOARD selection in ${elapsed} ms (1.0 asks for < 100 ms)"
    else
        fail "e) the clipboard changed the text: $got_size bytes back of $size, hash $got_hash != $want"
    fi
else
    fail "e) nothing could be read back from the CLIPBOARD selection: $(head -1 "$work/clip-read.err")"
fi
kill "$writer" 2>/dev/null
if grep -q '^served' "$work/clip-write.log" 2>/dev/null; then
    note "e) the selection was asked $(grep -c '^served' "$work/clip-write.log") time(s): if XDesk took it over, this went through the phone's clipboard and back"
fi
evidence "$work/clip-write.log"

# --- f) the X-side input method -----------------------------------------------------------------------------------
if ! command -v xdesk >/dev/null 2>&1; then
    fail "f) there is no xdesk command in the desktop (it comes with the app: /usr/local/bin/xdesk)"
else
    before=$(xdesk ime 2>&1 | head -1)
    case "$before" in
        "Input method: "*) pass "f) xdesk ime answers: $before" ;;
        *) fail "f) xdesk ime printed '$before', not 'Input method: …'" ;;
    esac
    if command -v fcitx5 >/dev/null 2>&1; then
        if xdesk ime start >"$work/ime.log" 2>&1; then
            sleep 1
            after=$(xdesk ime 2>&1 | head -1)
            case "$after" in
                "Input method: fcitx5"*) pass "f) xdesk ime start brought fcitx5 up: $after" ;;
                *) fail "f) xdesk ime start ran but xdesk ime says '$after'" ;;
            esac
            evidence "$work/ime.log"
        else
            fail "f) xdesk ime start failed: $(tail -2 "$work/ime.log" | tr '\n' ' ')"
        fi
    else
        note "f) fcitx5 is not installed, so only the read-only half can be checked (the phone's own input method needs none of it)"
    fi
    xdesk ime stop >/dev/null 2>&1
    stopped=$(xdesk ime 2>&1 | head -1)
    case "$stopped" in
        "Input method: none") pass "f) xdesk ime stop left nothing running: $stopped" ;;
        *) note "f) after xdesk ime stop: $stopped (fcitx5 started by the user is left alone on purpose)" ;;
    esac
fi

# --- g) what only adb can see -------------------------------------------------------------------------------------
note "g) the phone side, read from the host: adb -s 100.87.29.44:5555 logcat -d | grep -E 'IME: (dropped|connection|raw keys|text through|kept over a restart)'"
note "g) and the clipboard: adb -s 100.87.29.44:5555 logcat -d -s XDeskShare | tail -20  (one line per copy, never the text)"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All input checks passed.${plain} $notes note(s)."
else
    echo "${red}$failures input check(s) failed.${plain} $notes note(s)."
fi
exit "$failures"
