#!/bin/bash
# What a phone has to answer for its device integration: run it in the Ubuntu desktop's own terminal (not over SSH:
# the session bus and the portal belong to the session, and over SSH there is neither). It installs nothing; it opens
# one file chooser through the portal and ends it twice, and it writes only into $TMPDIR.
#
#   a) A file dialog opens on a fresh install with no manual apt step: the portal answers a FileChooser request, the
#      chooser window is mapped, and both ways a person or a program ends it - closing the request, Escape in the
#      dialog - take it away and answer the program that asked. This is the path a sandboxed program (and Chrome's
#      portal-enabled dialog) uses; an image without xdg-desktop-portal-gtk, with a backend the portal does not select,
#      or with a backend that never answers its requests, fails right here.
#   b) The phone's storage is in the dialog's sidebar: /mnt/xdesx and /mnt/phone are directories, are in the GTK
#      bookmarks GTK-based dialogs read, and gio can list them.
#   c) The cameras are the guest's devices (/dev/video0 and up, the video major - 81, which stat prints as 51, in hex),
#      listed as a browser lists them and globbed as a shell does, and sysfs and stat agree on the number.
#   d) The clipboard carries 64 KiB unchanged between two clients (the same hub the phone and the Mac use).
#   e) Thermal status is visible in the guest: the phone's thermal zones are readable and a temperature comes out of
#      them (the panel's half of this is on the phone; see the NOTEs).
#   f) What only adb can see is printed as the exact command: the notification listener bound, the battery, the
#      Android windows in the desktop.
#
# Usage: bash devices-check.sh [-v]
set -u

here=$(cd "$(dirname "$0")" && pwd)
probe=$here/xprobe.py
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-devices-check.XXXXXX")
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
# A question this check could not ask (a missing tool, a portal that did not answer): a NOTE by hand, a FAIL in the
# gate - a check that skipped its own assertion has proved nothing.
unmet() { if [ "${XDESX_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
evidence() { [ "$verbose" = 1 ] && sed -e 's/^/     /' "$@" ; return 0; }

cleanup() { rm -rf "$work"; }
trap cleanup EXIT

if [ -z "${DISPLAY:-}" ]; then
    echo "${red}FAIL${plain} no DISPLAY: run this in the desktop's own terminal"; exit 1
fi
xdpyinfo >/dev/null 2>&1 || { echo "${red}FAIL${plain} the X display $DISPLAY does not answer"; exit 1; }
echo "Checking the device integration on $DISPLAY of $(hostname), $(date)"
echo

for tool in xwininfo xprop gio; do
    command -v "$tool" >/dev/null 2>&1 ||
        unmet "x11-utils and libglib2.0-bin are needed here: $tool is missing (sudo apt install x11-utils libglib2.0-bin)"
done

# --- a) a file dialog through the portal --------------------------------------------------------------------------
# The portal's FileChooser has OpenFile/SaveFile/SaveFiles (1.21): OpenDialog was removed long ago, and asking for it
# answers UnknownMethod on an image where file dialogs otherwise work. The request's own object answers a Response
# signal (0 chosen, 1 cancelled, 2 failed), and the portal only lets the program that made the request end it: a
# second bus client is told "Unmatched caller". So one process (xportal.py) opens the dialog and cancels it, the way a
# program does: once by closing the request, once by pressing Escape in the dialog (the Cancel button's key). Both must
# take the dialog away and answer the program.
if ! python3 -c 'import gi' 2>/dev/null; then
    unmet "a) python3-gi is missing (sudo apt install python3-gi), so the portal cannot be asked from here"
elif ! command -v xprop >/dev/null 2>&1; then
    unmet "a) xprop is missing (sudo apt install x11-utils)"
else
    portal_case() {     # how (close|escape), what a person or a program would call it
        log=$work/portal-$1.log
        python3 "$here/xportal.py" cancel "$1" >"$log" 2>&1 || true
        evidence "$log"
        request=$(sed -n 's/^request=//p' "$log" | head -1)
        dialog=$(sed -n 's/^dialog=//p' "$log" | head -1)
        verdict=$(sed -n 's/^verdict=//p' "$log" | head -1)
        response=$(sed -n 's/^response=//p' "$log" | head -1)
        # The portal's own words and how long it took to say them, kept for the FAIL below: a refusal at once and a
        # portal that never answers are different bugs in different places.
        refusal=$(sed -n 's/^close=refused \(.*\): /\1: /p' "$log" | head -1)
        if [ -z "$request" ]; then
            fail "a) $2: the portal did not take a request: $(head -1 "$log")"
        elif [ -z "$dialog" ] || [ "$dialog" = none ]; then
            fail "a) $2: no chooser window appeared within 15 s ($verdict)"
        elif grep -q "^verdict=the request ended" "$log"; then
            pass "a) $2: $verdict"
            # A closed request answers nobody (the portal's own words), an escape answers with the dialog's response:
            # 1 is cancelled, and anything else is the backend's, not the program's, idea of what happened.
            if [ "$1" = escape ] && [ "$response" != 1 ]; then
                note "a) the dialog answered Response($response) to Escape; 1 (cancelled) is what the spec names"
            fi
        elif [ -n "$refusal" ]; then
            fail "a) $2: the portal refused to end the request ($refusal) — a program that closes its own file dialog
     (Firefox, Chrome, a save-as cancelled) is told the same, and the dialog stays on screen"
        else
            fail "a) $2: $verdict (request $request, dialog $dialog, Response ${response:-none})"
        fi
    }
    portal_case close "closing the request"
    portal_case escape "Cancel in the dialog"
fi

# --- b) the phone in the dialog's sidebar -------------------------------------------------------------------------
bookmarks=${XDG_CONFIG_HOME:-$HOME/.config}/gtk-3.0/bookmarks
missing=""
for path in /mnt/xdesx /mnt/phone; do
    if [ ! -d "$path" ]; then
        missing="$missing $path(not mounted)"
        continue
    fi
    if ! grep -Eq "^file://$path( |$)" "$bookmarks" 2>/dev/null; then
        missing="$missing $path(not in the sidebar)"
        continue
    fi
    if ! gio list "$path" >/dev/null 2>&1; then
        missing="$missing $path(gio cannot list it)"
    fi
done
if [ -z "$missing" ]; then
    pass "b) /mnt/xdesx and /mnt/phone are mounted, in the dialog's sidebar and listable"
elif [ "$(echo "$missing" | grep -c 'not mounted')" = 2 ]; then
    fail "b) neither the shared folder nor the phone's storage is mounted:$missing"
else
    fail "b) a place a dialog should offer is missing:$missing"
fi
evidence "$bookmarks"

# --- c) the cameras are devices of the guest ----------------------------------------------------------------------
# They are there whether a program streams or not (that the camera itself is off while nothing does is the app's,
# and the picture is the human check); a listing finds them, as a browser's does, and a shell's glob too - bash opens
# the directory of "/dev/*" as "/dev/" and asks whether it may be read before it lists it.
listed=$(ls /dev 2>/dev/null | grep '^video' | tr '\n' ' ')
if [ -n "$listed" ]; then
    pass "c) /dev lists the phone's cameras: $listed"
else
    fail "c) no /dev/video*: the phone's cameras are not devices of the guest (xdesx-camera is not running, or the app has no camera)"
fi
if [ -r /dev ] && [ -n "$(compgen -G '/dev/video0')" ]; then
    pass "c) /dev is readable and globs: ls /dev/video* finds $(compgen -G '/dev/video*' | tr '\n' ' ')"
else
    fail "c) a shell cannot glob /dev/video* (/dev readable: $( [ -r /dev ] && echo yes || echo no)): /dev does not answer as a directory a program may read"
fi
major=$(printf '%x' 81)  # what stat -c %t prints for V4L2's major, 81: 0x51
for i in 0 1; do
    node=/dev/video$i
    [ -e "$node" ] || continue
    case $(stat -c '%F %t' "$node" 2>/dev/null) in
        "character special file $major") pass "c) $node is $(stat -c '%F %t:%T' "$node"), the video major (81)" ;;
        *) fail "c) $node is $(stat -c '%F %t:%T' "$node" 2>/dev/null || echo 'not there'), not a camera of the video major (81)" ;;
    esac
    # the number a program that enumerates by sysfs reads, and the one stat() gives: two answers, one device
    sysfs=$(cat "/sys/class/video4linux/video$i/dev" 2>/dev/null)
    if [ -n "$sysfs" ]; then
        if [ "$(printf '%x:%x' "${sysfs%%:*}" "${sysfs##*:}")" = "$(stat -c '%t:%T' "$node" 2>/dev/null)" ]; then
            pass "c) sysfs says $sysfs for video$i and stat() agrees: one device, not two"
        else
            fail "c) sysfs says $sysfs for video$i, stat() says $(stat -c '%t:%T' "$node" 2>/dev/null): a browser reads one and opens the other"
        fi
    fi
done
if command -v ffmpeg >/dev/null 2>&1; then
    note "c) a frame, and the camera off again once nothing streams, need a program that streams: ffmpeg -f v4l2 -i /dev/video0 (media-check takes five frames)"
else
    unmet "c) no ffmpeg (sudo apt install ffmpeg): no frame was read through the device"
fi

# --- d) clipboard, 64 KiB -----------------------------------------------------------------------------------------
text=$work/clip.txt
{
    printf 'Gerät 集成 检查 € ß é 😀\n'
    for i in $(seq 1 4000); do printf 'Zeile %04d mit Umlauten äöü und CJK 中文测试\n' "$i"; done
} >"$work/clip-all.txt"
head -c 65536 "$work/clip-all.txt" >"$text"
size=$(wc -c <"$text")
want=$(sha256sum "$text" | cut -d' ' -f1)
python3 "$probe" clip-write "$text" >"$work/clip-write.log" 2>"$work/clip-write.err" &
writer=$!
sleep 2
if got=$(python3 "$probe" clip-read 2>"$work/clip-read.err"); then
    if [ "${got%% *}" = "$want" ]; then
        pass "d) $size bytes of text came back from the CLIPBOARD selection unchanged"
    else
        fail "d) the clipboard changed the text (${got##* } bytes back, hash differs)"
    fi
else
    fail "d) nothing could be read back from the CLIPBOARD selection: $(head -1 "$work/clip-read.err")"
fi
kill "$writer" 2>/dev/null

# --- e) thermal ---------------------------------------------------------------------------------------------------
if [ -d /sys/class/thermal ] && ls /sys/class/thermal/thermal_zone*/temp >/dev/null 2>&1; then
    hottest=$(cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | sort -n | tail -1)
    zones=$(ls -d /sys/class/thermal/thermal_zone* 2>/dev/null | wc -l)
    if [ -n "$hottest" ] && [ "$hottest" -gt 0 ]; then
        pass "e) the phone's thermal zones are readable in the guest: $zones zones, hottest ${hottest} millidegrees (1.0 wants this used to cap the render percent)"
    else
        fail "e) the thermal zones are there but none reports a temperature"
    fi
else
    fail "e) no thermal zone is readable in the guest: throttling stays invisible, and 1.0 wants it in the panel and in a file here"
fi

# --- f) what no script here can see -------------------------------------------------------------------------------
# The first two are read on the phone by linux/check/host.sh (devices/f-listener, devices/f-battery); the rest needs eyes.
manual devices/f-listener "the notification listener bound: dumpsys notification, and settings get secure enabled_notification_listeners"
manual devices/f-battery "battery the panel must match: dumpsys battery | grep -E 'level|status|AC powered'"
manual devices/picture "the camera's picture: colour, upright, not mirrored; the panel's battery and network text; and a notification after a reboot (a human)"
manual devices/windows-two "two Android apps as two windows with their titles (dumpsys display | grep -i xdesx names them); closing one leaves one (a human)"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All device checks passed.${plain} $notes note(s)."
else
    echo "${red}$failures device check(s) failed.${plain} $notes note(s)."
fi
exit "$failures"
