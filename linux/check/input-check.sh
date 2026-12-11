#!/bin/bash
# What a phone has to answer for input: run it in the Ubuntu desktop's own terminal (not over SSH: the X display, the
# session bus and the module cache are the app's, and over SSH there is no DISPLAY). It installs nothing and changes
# nothing: it writes only into $TMPDIR and it opens no window of its own.
#
#   a) The X server has its own pointer and keyboard and xdesx added no second device to them. The device list can
#      only be read by name here (a fresh image has no xinput); a name xdesx invents is what would go wrong.
#   b) The X keyboard map is a whole layout, not a scrambled one: the home row is a s d f and the letters that tell
#      the layouts apart (q/w/y/z) are where that layout has them - keycode = Linux scan code + 8, which is what
#      xdesx's key events are built on. Then every character a German or French keyboard types is either in the map
#      already or can be added to a spare keycode, which is how xdesx sends text the phone's keyboard composed.
#   c) A relative pointer move is exactly the distance asked for: X has no acceleration on it, and a touchpad that
#      moves 100 px must move the desktop's pointer 100 px.
#   d) The caret tools are in place: xdesx's terminal module is in the module cache and xdesx-accessible-caret is
#      listening. A helper that stopped says here (and in /tmp/xdesx-caret.log) why; what it reports needs a focused
#      text field in a program, which the human check has.
#   e) The clipboard carries 64 KiB unchanged: written as a selection by one client, read back by another. A failure
#      names the side it failed on: the writer (xdesx never asked it), xdesx (it holds the selection with nothing in
#      it: the phone's clipboard did not come back), or nobody (the writer let go and nothing took over).
#   f) The phone side is read over adb (logcat), which this script cannot reach from the guest: the two lines to
#      look for are named, and printed as a NOTE.
#
# Usage: bash input-check.sh            (add -v for the evidence of every check)
set -u

here=$(cd "$(dirname "$0")" && pwd)
probe=$here/xprobe.py
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-input-check.XXXXXX")
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi

pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
# What only a human can judge: the gate's table lists it as "not verified".
manual() { echo "MANUAL $*"; }
# A question this check could not ask: a NOTE by hand, a FAIL in the gate (all.sh sets XDESX_CHECK_GATE=1).
unmet() { if [ "${XDESX_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
evidence() { [ "$verbose" = 1 ] && sed -e 's/^/     /' "$@" ; return 0; }

cleanup() {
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
        fail "a) xdesx left its own device in the X server: $invented"
    elif [ -n "$repeated" ]; then
        fail "a) the same device is there twice: $repeated"
    else
        pass "a) $count X input devices, none of them xdesx's own (the classes cannot be read this way, names can)"
    fi
    evidence "$devices"
else
    unmet "a) the device list could not be read: $(head -1 "$work/devices.err")"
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
    unmet "b) xmodmap -pke answered nothing: $(head -1 "$work/keymap.err") (sudo apt install x11-xserver-utils)"
fi

# --- c) relative pointer motion ------------------------------------------------------------------------------------
if delta=$(python3 "$probe" warp 100 0 2>"$work/warp.err"); then
    if [ "$delta" = "100 0" ]; then
        pass "c) a relative move of 100 px moves the pointer 100 px (no acceleration)"
    else
        fail "c) a relative move of 100 px moved the pointer $delta"
    fi
else
    unmet "c) the pointer could not be moved: $(head -1 "$work/warp.err")"
fi

# --- d) the caret tools --------------------------------------------------------------------------------------------
caret=/usr/local/bin/xdesx-accessible-caret
module=missing
grep -q 'im-vte-anchor' /usr/local/bin/xdesx-immodules.cache 2>/dev/null && module=present
if [ ! -x "$caret" ]; then
    fail "d) $caret is not installed, so nothing publishes the caret (the terminal module cache entry is $module)"
elif [ "$module" != present ]; then
    fail "d) /usr/local/bin/xdesx-immodules.cache has no im-vte-anchor: the terminal's input method module is not registered (no caret follows there)"
else
    # The helper listens until something kills it, so 124 is a helper that works. Any other exit is a helper that
    # stopped, and the line it left says why - the session starts it with the same words in /tmp/xdesx-caret.log.
    timeout 6 "$caret" >"$work/caret.out" 2>"$work/caret.err"
    status=$?
    reason=$(grep -v '^$' "$work/caret.err" | tail -1)
    if [ "$status" -eq 124 ]; then
        pass "d) the terminal module is in the module cache and xdesx-accessible-caret is listening for caret events (a focused text field is the human check)"
    else
        [ -n "$reason" ] || reason=$(grep -v '^$' /tmp/xdesx-caret.log 2>/dev/null | tail -1)
        fail "d) the terminal module is $module, but xdesx-accessible-caret stopped (exit $status): ${reason:-it said nothing}"
    fi
    evidence "$work/caret.err"
fi

# --- e) clipboard, 64 KiB both ways -------------------------------------------------------------------------------
text=$work/clip.txt
{
    printf 'xdesx 输入 检查 € ß é 😀\n'
    for i in $(seq 1 4000); do printf 'Zeile %04d mit Umlauten äöü und CJK 中文测试\n' "$i"; done
} >"$work/clip-all.txt"
head -c 65536 "$work/clip-all.txt" >"$text"      # the size 1.0 has to carry: 64 KiB
size=$(wc -c <"$text")
want=$(sha256sum "$text" | cut -d' ' -f1)
python3 "$probe" clip-write "$text" >"$work/clip-write.log" 2>"$work/clip-write.err" &
writer=$!
for i in $(seq 1 50); do grep -q '^owner' "$work/clip-write.log" 2>/dev/null && break; sleep 0.1; done
# Read it three times and keep the fastest: one read pays for a process start and a Python import, and the bar is what
# a program that reads the clipboard waits for (< 100 ms for 64 KiB). The old check printed the number and passed
# whatever it was.
got=
best=
for attempt in 1 2 3; do
    start=$(date +%s%N)
    one=$(python3 "$probe" clip-read 2>"$work/clip-read.err") || continue
    took=$(( ($(date +%s%N) - start) / 1000000 ))
    got=$one
    if [ -z "$best" ] || [ "$took" -lt "$best" ]; then best=$took; fi
done
if [ -n "$got" ]; then
    got_size=${got##* }
    got_hash=${got%% *}
    if [ "$got_hash" != "$want" ]; then
        fail "e) the clipboard changed the text: $got_size bytes back of $size, hash $got_hash != $want"
    elif [ "${best:-9999}" -gt 100 ]; then
        fail "e) $size bytes came back unchanged but took ${best} ms (1.0 asks for < 100 ms)"
    else
        pass "e) $size bytes of text came back unchanged from the CLIPBOARD selection in ${best} ms (1.0 asks for < 100 ms)"
    fi
else
    # clip-read says which side it could not get the text from: the writer (the X server never asked it), xdesx (it
    # holds the selection but has nothing in it), or nobody (the writer let go and nothing took over).
    fail "e) nothing could be read back from the CLIPBOARD selection: $(head -1 "$work/clip-read.err")"
fi
kill "$writer" 2>/dev/null
wait "$writer" 2>/dev/null
if grep -q '^cleared' "$work/clip-write.log" 2>/dev/null; then
    note "e) the writer was asked $(grep -c '^served' "$work/clip-write.log") time(s) and xdesx took the selection over $(sed -n 's/^cleared //p' "$work/clip-write.log" | head -1) ms later: the text went through the phone's clipboard"
elif [ -s "$work/clip-write.log" ]; then
    note "e) the writer was asked $(grep -c '^served' "$work/clip-write.log") time(s) and kept the selection: xdesx never read it back through the phone"
fi
evidence "$work/clip-write.log"

# --- f) what no script here can see -------------------------------------------------------------------------------
# The phone side needs adb from a computer (linux/check/host.sh reads input/f-ime and input/f-clip); the gestures, the
# text and the feel need a human. Both are MANUAL: the gate's table counts an item as READ once the computer read it,
# and as MANUAL until then.
manual input/f-ime "the phone's input bridge: logcat -d | grep 'IME: ' (what it said, and no call dropped on a replaced connection)"
manual input/f-clip "the phone's clipboard: no copy's text in logcat -d (a copy may log that it happened, never the text)"
manual input/gestures "every gesture in SHORTCUTS.md §5 (pad, keyboard, Ctrl+Alt) emits its documented action (a human, in the live shell)"
manual input/text "text input: 500 characters of CJK + emoji + autocorrect through Gboard and fcitx5-android, no loss, no duplication"
manual input/caret "the caret box and the tap/drag latency, haptics, and two-finger inertia (a human in Chrome, Firefox, LibreOffice)"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All input checks passed.${plain} $notes note(s)."
else
    echo "${red}$failures input check(s) failed.${plain} $notes note(s)."
fi
exit "$failures"
