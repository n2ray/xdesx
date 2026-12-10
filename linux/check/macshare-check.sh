#!/bin/bash
# What macOS Screen Sharing (a Mac's own desktop, nothing installed on the Mac) must answer for: a log-driven check.
# The state lives in the app on the phone, so this reads XDesk's own log over adb and types nothing on the phone. Run it
# from a computer that has adb (the desktop's terminal or a Mac), not inside the guest, which cannot reach adb.
#
#   sh linux/check/macshare-check.sh                  # asks the phone for its log and says what to do meanwhile
#   sh linux/check/macshare-check.sh --log saved.log  # the same checks on a saved `adb logcat -d`
#   sh linux/check/macshare-check.sh --wait 240       # longer for the human (default 90 s)
#
#   a) CODEC: the codec chosen before the connection, HEVC with a hardware decoder for the size, else H.264.
#   b) The first picture: CONNECTED and FIRST_FRAME within 12 s of asking (10 s is what it costs today; the 1.4 s
#      and 5 s sleeps in DirectSession plus an IDR). No picture: the DETACH line says why - the RTP each stream got,
#      what SRTP refused of it, the octets and the first packet's time (beta.43: video rtp=0, the Mac sent nothing).
#   c) The picture is the size asked, or the log says which other size the Mac made (VIDEO ... (asked WxH)).
#   d) Coming back: FIRST_FRAME ... (shown again) within 1.5 s and no new CONNECTED (the session was kept, not remade).
#   e) Every WINDOW_MODE (a rotation, a resize) is followed by a picture, and no mode change repeats without one.
#   f) No "already has an active sharing session": a session that ended leaves the UDP ports free.
#   g) Audio: the 10 s XDeskShareAudio report is there, lost <= 2, audioHz 46-50 k, and never au growing with
#      pcmFrames 0 - that is the hardcoded AAC-ELD format meeting a Mac that sends another (AUDIO_UNSUPPORTED).
#   h) Idle: a Mac that stopped sending either kept sending frames, or one restart/wake brought the picture back.
#   i) Teardown, with adb: nothing listens on 5900/5901 and no screen-sharing thread survives a Disconnect.
#   j) The JVM checks (lorie-app/src/test/screenshare/run.sh) exit 0.
#   k) The media offer the generated resources produce: one tile, the codec bank's format records and encoder feature
#      list, ten transport modes, the payload type of the codec chosen, the 60 Mbit/s mode, at the size asked (OFFER,
#      one line per media configuration). See docs/mac-share-provenance.md for the resources and what to change if this
#      is where it stops.
#
# Exit: 0 all pass, 1 a failure, 2 nothing to test (no log and no device).
set -u

device=${XDESK_PHONE:-100.87.29.44:5555}
saved=
wait_s=90
while [ $# -gt 0 ]; do
    case "$1" in
        --log)    saved=$2; shift 2 ;;
        --device) device=$2; shift 2 ;;
        --wait)   wait_s=$2; shift 2 ;;
        -h|--help) sed -n '2,29p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-macshare-check.XXXXXX")
trap 'rm -rf "$work"' EXIT
log=$work/logcat.txt
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
line() { echo "     $*"; }

# --- the log ------------------------------------------------------------------------------------------------------
if [ -n "$saved" ]; then
    [ -r "$saved" ] || { echo "cannot read $saved" >&2; exit 2; }
    cp "$saved" "$log"
else
    command -v adb > /dev/null || { echo "no adb: pass --log <saved logcat> or run this where adb reaches the phone" >&2; exit 2; }
    if ! adb -s "$device" get-state > /dev/null 2>&1; then
        echo "no device at $device (adb devices) - nothing to test" >&2
        exit 2
    fi
    adb -s "$device" logcat -c || exit 2
    cat <<EOF
Do this on the phone now, in this order:
  1. open the Mac from the dock and wait for the picture (it takes about ten seconds);
  2. put a Linux app on the screen, then open the Mac again (the picture must come back at once);
  3. rotate the phone once, or change the UI size, and wait for the picture;
  4. play some sound on the Mac for ten seconds, then leave everything alone for three minutes;
  5. press any key or click on the phone once (nothing on the Mac may happen);
  6. Disconnect the Mac, then open it again and wait for the picture.

Reading the log in ${wait_s} s (Enter now if you are done):
EOF
    read -r -t "$wait_s" _ || true
    adb -s "$device" logcat -d -s XDeskScreenShare:I XDeskShareAudio:I XDeskShare:I XDeskShareAudio:W > "$log"
fi
[ -s "$log" ] && grep -q . "$log" || { echo "the log is empty: was the Mac opened?" >&2; exit 2; }

# Whole-line helpers: count and pick values out of the tag lines.
n() { grep -c -- "$1" "$log" || true; }
first() { grep -m1 -- "$1" "$log" || true; }
field() { sed -n "s/.*$1\([0-9][0-9]*\).*/\1/p" | head -1; }

echo "XDesk Screen Sharing: $(n 'CONNECTED after') connection(s), $(n 'WINDOW_MODE') mode change(s), $(n 'FIRST_FRAME') first frame(s)"

# --- a) the codec -------------------------------------------------------------------------------------------------
codec=$(first 'CODEC ')
if [ -z "$codec" ]; then
    fail "a) no CODEC line: nothing chose a codec"
else
    pass "a) $(echo "$codec" | sed 's/.*CODEC //')"
    [ "$(n 'HEVC_FALLBACK')" -gt 0 ] && note "a) HEVC fell back to H.264: $(first 'HEVC_FALLBACK' | sed 's/.*HEVC_FALLBACK //')"
fi

# --- b) connect and the first picture -----------------------------------------------------------------------------
connected=$(first 'CONNECTED after' | field 'CONNECTED after ')
if [ -z "$connected" ]; then
    fail "b) no CONNECTED line: the session never came up"
elif [ "$connected" -le 12000 ]; then
    pass "b) CONNECTED after ${connected} ms"
else
    fail "b) CONNECTED after ${connected} ms, over 12 s"
fi
first_frame=$(first 'FIRST_FRAME.*(connect)' | field 'ms=')
if [ -z "$first_frame" ]; then
    fail "b) no first picture on the first connection"
    detach=$(first 'DETACH ' | sed 's/.*DETACH //')
    if [ -n "$detach" ]; then
        line "the DETACH line says: $detach"
    else
        line "and no DETACH line: nothing says what the media did (docs/mac-share-provenance.md, step 4)"
    fi
elif [ "$first_frame" -le 12000 ]; then
    pass "b) first picture after $first_frame ms"
else
    fail "b) first picture after $first_frame ms, over 12 s"
fi

# --- c) the size --------------------------------------------------------------------------------------------------
video=$(first 'VIDEO ')
if [ -z "$video" ]; then
    fail "c) no VIDEO line: the picture's size was never reported"
elif echo "$video" | grep -q 'as asked'; then
    pass "c) $(echo "$video" | sed 's/.*VIDEO //')"
else
    note "c) the Mac made another size: $(echo "$video" | sed 's/.*VIDEO //')"
fi

# --- d) shown again -----------------------------------------------------------------------------------------------
shown=$(grep 'FIRST_FRAME.*(shown again)' "$log" | head -1)
if [ -z "$shown" ]; then
    note "d) nothing came back to the screen in this run (open a Linux app, then the Mac again)"
else
    ms=$(echo "$shown" | field 'ms=')
    if [ "$(n 'CONNECTED after')" -gt 1 ]; then
        fail "d) the picture came back in ${ms} ms, but the connection was made again ($(n 'CONNECTED after') times)"
    elif [ "$ms" -le 1500 ]; then
        pass "d) shown again after ${ms} ms on the same connection"
    else
        fail "d) shown again after ${ms} ms, over 1.5 s"
    fi
fi

# --- e) mode changes ----------------------------------------------------------------------------------------------
if [ "$(n 'WINDOW_MODE')" -eq 0 ]; then
    note "e) no mode change in this run (rotate the phone or change the UI size)"
else
    # every WINDOW_MODE needs a picture after it: another FIRST_FRAME or a VIDEO line later in the log
    if awk '/WINDOW_MODE/ {if (mode && !got) bad=1; mode=1; got=0; next} /FIRST_FRAME|VIDEO / {got=1}
            END {if (mode && !got) bad=1; exit bad ? 1 : 0}' "$log"; then
        pass "e) each of the $(n 'WINDOW_MODE') mode change(s) was followed by a picture"
    else
        fail "e) a mode change got no picture after it (a black screen at the new size)"
    fi
fi

# --- f) one session per Mac ---------------------------------------------------------------------------------------
if [ "$(n 'already has an active sharing session')" -gt 0 ]; then
    fail "f) a connection was refused with \"already has an active sharing session\": a session's UDP port was still taken"
else
    pass "f) no session was refused for a port still in use"
fi

# --- g) audio -----------------------------------------------------------------------------------------------------
report=$(grep 'au=' "$log" | tail -1)
if [ -z "$report" ]; then
    note "g) no XDeskShareAudio report in this run (the Mac's sound has to play for a few seconds)"
else
    lost=$(echo "$report" | field 'lost=')
    hz=$(echo "$report" | sed -n 's/.*audioHz=\([0-9][0-9]*\).*/\1/p' | head -1)
    au=$(echo "$report" | field 'au=')
    pcm=$(echo "$report" | field 'pcmFrames=')
    if [ "$(n 'AUDIO_UNSUPPORTED')" -gt 0 ]; then
        fail "g) the Mac's sound was not understood: $(first 'AUDIO_UNSUPPORTED' | sed 's/.*AUDIO_UNSUPPORTED //')"
    elif [ "${au:-0}" -gt 0 ] && [ "${pcm:-0}" -eq 0 ]; then
        fail "g) $au access units decoded to nothing: the Mac's sound is another format, silently"
    elif [ "${lost:-99}" -le 2 ] && [ "${hz:-0}" -ge 46000 ] && [ "${hz:-0}" -le 50000 ]; then
        pass "g) audio au=$au pcmFrames=$pcm lost=$lost audioHz=$hz"
    else
        fail "g) audio lost=$lost audioHz=$hz (want lost <= 2, 46-50 kHz): $(echo "$report" | sed 's/.*au=/au=/')"
    fi
fi

# --- h) idle and the Mac's own display sleep ----------------------------------------------------------------------
woken=$(first 'Woken after')
restarted=$(first 'No frame after showing again')
if [ -z "$woken" ] && [ -z "$restarted" ] && [ "$(n 'No frame after resize')" -eq 0 ]; then
    note "h) the Mac did not stop sending in this run (leave it 3 minutes and press a key)"
else
    restarting=$(grep -c 'restarting the Mac.s media' "$log" || true)
    if [ -n "$woken" ]; then
        pass "h) $(echo "$woken" | sed 's/.*XDeskScreenShare: //')"
        line "after a restart, look at the picture: it must be back within 3 s of the click"
    fi
    [ "$restarting" -gt 0 ] && note "h) the Mac's media was restarted $restarting time(s): a recovery costs a renegotiation, 1-2 s"
    if [ "$(n 'FIRST_FRAME.*(shown again)')" -eq 0 ]; then
        fail "h) the media was restarted but no picture came back"
    fi
fi

# --- i) teardown, the parts only adb sees -------------------------------------------------------------------------
if [ -n "$saved" ]; then
    note "i) teardown, after a Disconnect: adb -s $device shell ss -uanp | grep -E ':590[01] ' (must print nothing)"
    note "i) no thread left:            adb -s $device shell ps -T -p \$(adb -s $device shell pidof io.github.n2ray.xdesx) | grep screen-sharing"
elif adb -s "$device" shell ss -uan 2>/dev/null | grep -qE ':590[01] '; then
    fail "i) something still listens on 5900/5901 after the Disconnect: $(adb -s "$device" shell ss -uan | grep -E ':590[01] ' | tr '\n' ' ')"
else
    pass "i) no UDP listener on 5900/5901"
    threads=$(adb -s "$device" shell ps -T -p "$(adb -s "$device" shell pidof io.github.n2ray.xdesx | tr -d '\r')" 2>/dev/null | grep -c 'screen-sharing' || true)
    [ "${threads:-0}" -eq 0 ] && pass "i) no screen-sharing thread left" || fail "i) $threads screen-sharing thread(s) still running"
fi

# --- j) the JVM checks --------------------------------------------------------------------------------------------
jar=${ANDROID_JAR:-${ANDROID_HOME:-/usr/lib/android-sdk}/platforms/android-34/android.jar}
if ! command -v javac > /dev/null || [ ! -r "$jar" ]; then
    note "j) no javac or android.jar here: sh lorie-app/src/test/screenshare/run.sh where the repo is built"
elif sh "$root/lorie-app/src/test/screenshare/run.sh" > "$work/jvm.txt" 2>&1; then
    pass "j) the JVM checks pass: $(grep ' ok$' "$work/jvm.txt" | tr '\n' ' ')"
else
    fail "j) the JVM checks fail: $(tail -5 "$work/jvm.txt" | tr '\n' ' ')"
fi

# --- k) the media offer the generated resources produce -----------------------------------------------------------
offer=$(first 'OFFER ')
if [ -z "$offer" ]; then
    fail "k) no OFFER line: this build does not say what it offered the Mac"
else
    body=$(echo "$offer" | sed 's/.*OFFER //')
    codec=$(first 'CODEC ' | sed 's/.*CODEC //' | awk '{print $1}')
    problems=
    echo "$body" | grep -q 'tiles=1' || problems="$problems, more than one tile"
    echo "$body" | grep -q 'tiers=10' || problems="$problems, not the ten transport modes"
    echo "$body" | grep -q 'bitrate=60000000' || problems="$problems, another bandwidth mode than the one generated"
    case "$codec" in
        hevc) echo "$body" | grep -q '^hevc payload=100 ' || problems="$problems, no HEVC bank 100" ;;
        avc|h264) echo "$body" | grep -q '^h264 payload=123 ' || problems="$problems, no H.264 bank 123" ;;
    esac
    if [ -n "$problems" ]; then
        fail "k) the offer is not what the resources generate:$problems ($body)"
    elif [ "$(n 'OFFER ')" -gt 1 ]; then
        pass "k) $(n 'OFFER ') offers, each $body"
        line "one per media configuration: a mode change or a recovery makes a new one, and each must be followed by a picture"
    else
        pass "k) $body"
    fi
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}all checks pass${plain}"
    exit 0
fi
echo "${red}$failures check(s) failed${plain}"
exit 1
