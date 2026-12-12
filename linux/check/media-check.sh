#!/bin/bash
# The phone's microphone and cameras where a browser looks for them. It needs no display: the browsers run headless
# and their answers come back as text over 127.0.0.1. It runs in the desktop's terminal or over SSH, writes only into
# $TMPDIR, and changes nothing.
#
#   a) PipeWire has the phone's microphone as a source, and the Pulse socket answers at $XDG_RUNTIME_DIR/pulse/native,
#      the place every Pulse client looks without being told
#   b) the cameras are V4L2 devices of the guest: /sys/class/video4linux names them, /dev lists them and a shell
#      globs them, /dev/video0 is a character device of the video major (81 - stat prints it as 51, in hex) and sysfs
#      and stat agree on the number, and v4l2-ctl and ffmpeg (when installed) read a camera through it
#   c) Google Chrome - xdesk-core's wrapper, the one the menu starts - gets the microphone and both cameras, and
#      lists them by name: it asks for each (the grant that shows a name, and the must-have itself)
#   d) Firefox does the same and is still alive afterwards; a browser that goes away there has failed the
#      must-have whether or not it left a crash report
#
# Usage: bash media-check.sh [-v]     (-v prints what the browsers reported)
set -u

work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-media-check.XXXXXX")
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0
server= chrome= firefox=

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
# What only a human can judge: printed so the suite's table says "not verified" instead of counting it as a pass.
manual() { echo "MANUAL $*"; }
# A tool this check needs. In the gate (XDESK_CHECK_GATE=1, all.sh installs them) its absence is a FAIL: a check that
# skips its own assertion has proved nothing. By hand it is a NOTE with the package to install.
need() {
    command -v "$1" >/dev/null 2>&1 && return 0
    if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$2"; else note "$2"; fi
    return 1
}

cleanup() {
    [ -n "$server" ] && kill "$server" 2>/dev/null
    [ -n "$chrome" ] && kill "$chrome" 2>/dev/null
    [ -n "$firefox" ] && kill "$firefox" 2>/dev/null
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

# The session's own environment (the desktop's terminal already has it, and the check runs there): the runtime directory,
# the session bus, the display. Over SSH there is none of it, and b) needs the bus.
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp/runtime-xdesk}
export PULSE_SERVER=${PULSE_SERVER:-unix:$XDG_RUNTIME_DIR/pulse/native}

echo "Checking the microphone and the cameras on $(hostname), $(date)"

# ---- the page both browsers load: every step its own line, so a browser that stops halfway says where -------------
cat >"$work/devices.html" <<'HTML'
<!doctype html><meta charset=utf-8><body>
<script>
function send(t) { fetch('/r?d=' + encodeURIComponent(t)).catch(() => {}); }
function race(p, ms, what) {
  return Promise.race([p, new Promise((_, no) => setTimeout(() => no(new Error(what + ' timed out')), ms))]);
}
(async () => {
  /* The microphone and the camera are asked for first: a grant is what shows their names, and it is the question
   * the must-have is about - a device that is listed but cannot be opened has failed it all the same. */
  for (const kind of ['audio', 'video']) {
    try {
      const s = await race(navigator.mediaDevices.getUserMedia({[kind]: true}), 20000, 'getUserMedia ' + kind);
      send('granted ' + kind + ' ' + s.getTracks().map(t => t.label || '(no label)').join('|'));
      s.getTracks().forEach(t => t.stop());
    } catch (e) { send('grantedERR ' + kind + ' ' + e.name + ': ' + e.message); }
  }
  try {
    const d = await race(navigator.mediaDevices.enumerateDevices(), 15000, 'enumerate');
    send('enumerate ' + d.length);
    for (const x of d) send('dev ' + x.kind + ' ' + (x.label || '(no label)'));
    /* And each camera by its own device id: a browser that lists two cameras has to open the one that was asked for -
     * the back one too, and while the other is still alive, as a page that switches camera does. A device whose
     * answers make the browser take the second camera for the first fails here and nowhere else. */
    for (const x of d.filter(y => y.kind === 'videoinput')) {
      try {
        const s = await race(navigator.mediaDevices.getUserMedia({video: {deviceId: {exact: x.deviceId}}}),
                             20000, 'by device id');
        send('byid ' + (x.label || '(no label)') + ' granted');
        s.getTracks().forEach(t => t.stop());
        await new Promise(r => setTimeout(r, 800));
      } catch (e) { send('byid ' + (x.label || '(no label)') + ' ' + e.name + ': ' + e.message); }
    }
  } catch (e) { send('enumerateERR ' + e.message); }
  send('done ' + (navigator.userAgent.indexOf('Firefox') >= 0 ? 'firefox' : 'chrome'));
})();
</script>
HTML

port=18789
for i in 0 1 2 3 4; do
    python3 -m http.server $((port + i)) --bind 127.0.0.1 --directory "$work" >"$work/http.log" 2>&1 &
    server=$!
    sleep 0.7
    if kill -0 "$server" 2>/dev/null; then port=$((port + i)); break; fi
    server=
done
[ -n "$server" ] || { echo "${red}FAIL${plain} no free port for the probe page"; exit 1; }
url=http://127.0.0.1:$port/devices.html

# What the page sent, decoded, one line each - from the request log of the probe's own web server.
results() {
    [ -s "$work/http.log" ] || return 0
    python3 - "$work/http.log" <<'PY'
import sys, re, urllib.parse
seen = []
for line in open(sys.argv[1], errors='replace'):
    m = re.search(r'"GET /r\?d=([^ ]*) HTTP', line)
    if not m:
        continue
    t = urllib.parse.unquote(m.group(1))
    if t not in seen:
        seen.append(t)
        print(t)
PY
}

# ---- a) the graph -----------------------------------------------------------------------------------------------
sources=$(pactl list short sources 2>&1)
if echo "$sources" | grep -qw xdesk-mic; then
    pass "a) PipeWire offers the phone's microphone as a source (xdesk-mic)"
else
    fail "a) PipeWire has no xdesk-mic source: $(echo "$sources" | head -1)"
fi
if [ -S "$XDG_RUNTIME_DIR/pulse/native" ]; then
    pass "a) the Pulse socket is where every client looks for it ($XDG_RUNTIME_DIR/pulse/native)"
else
    fail "a) no Pulse socket at $XDG_RUNTIME_DIR/pulse/native: only clients told PULSE_SERVER would have sound"
fi

# ---- b) the cameras as V4L2 devices ------------------------------------------------------------------------------
names=$(grep -h . /sys/class/video4linux/*/name 2>/dev/null | tr '\n' ',')
if [ -n "$names" ]; then
    pass "b) /sys/class/video4linux names the cameras ($names)"
else
    fail "b) /sys/class/video4linux has no camera: xdesk-camera is not running, or the app has no camera to offer"
fi
if [ -e /dev/video0 ]; then
    pass "b) /dev/video0 exists"
else
    fail "b) no /dev/video0: a program that opens one finds no camera"
fi
# The listing is a separate answer: Android's own /dev cannot be read, and a browser finds cameras by listing it. What
# stat() calls 81:0 the kernel prints as %t:%T in hexadecimal, 51:0 - 0x51 is V4L2's major, 81.
major=$(printf '%x' 81)
if [ -e /dev/video0 ]; then
    case $(stat -c '%F %t' /dev/video0 2>/dev/null) in
        "character special file $major")
            pass "b) /dev/video0 exists, and stat() calls it a character device ($(stat -c '%F %t:%T' /dev/video0))" ;;
        *) fail "b) /dev/video0 is $(stat -c '%F %t:%T' /dev/video0 2>/dev/null), not a character device of the video major (81)" ;;
    esac
else
    fail "b) no /dev/video0 to stat: a program that opens one finds no camera"
fi
listed=$(ls /dev 2>/dev/null | grep '^video' | tr '\n' ' ')
if [ -n "$listed" ]; then
    pass "b) a listing of /dev has the cameras ($listed)"
else
    fail "b) /dev lists no video*: a program that looks for cameras by reading /dev (Chrome does) sees none"
fi
# And the directory as a shell needs it: bash opens the directory of "/dev/*" as "/dev/" and asks whether it may be
# read before it lists it, so `ls /dev/video*` is a different question from `ls /dev` - and the one a person asks.
if [ -r /dev ] && [ -n "$(compgen -G '/dev/video0')" ]; then
    pass "b) /dev is readable and globs: ls /dev/video* finds $(compgen -G '/dev/video*' | tr '\n' ' ')"
else
    fail "b) a shell cannot glob /dev/video* (/dev readable: $( [ -r /dev ] && echo yes || echo no)): Android's /dev answers, not the guest's"
fi
sysfs=$(cat /sys/class/video4linux/video0/dev 2>/dev/null)
if [ -n "$sysfs" ] && [ "$(printf '%x:%x' "${sysfs%%:*}" "${sysfs##*:}")" = "$(stat -c '%t:%T' /dev/video0 2>/dev/null)" ]; then
    pass "b) sysfs says $sysfs for video0 and stat() agrees: one device, not two"
else
    fail "b) sysfs says '${sysfs:-nothing}' for video0, stat() says '$(stat -c '%t:%T' /dev/video0 2>/dev/null)': a browser reads one and opens the other"
fi
if need v4l2-ctl "b) no v4l2-ctl (sudo apt install v4l-utils): the device's own answers are unchecked"; then
    info=$(timeout 10 v4l2-ctl -d /dev/video0 --info 2>&1)
    case $info in
        *"Phone back camera"*) pass "b) v4l2-ctl reads the back camera: $(echo "$info" | grep -m1 'Card type')" ;;
        *) fail "b) v4l2-ctl -d /dev/video0 --info: $(echo "$info" | head -1)" ;;
    esac
    fmts=$(timeout 10 v4l2-ctl -d /dev/video0 --list-formats 2>&1)
    case $fmts in
        *"NV12"*|*"YUYV"*) pass "b) v4l2-ctl lists the formats a browser takes" ;;
        *) fail "b) v4l2-ctl --list-formats: $(echo "$fmts" | head -2 | tr '\n' ' ')" ;;
    esac
fi
if need ffmpeg "b) no ffmpeg (sudo apt install ffmpeg): no frame was read through V4L2"; then
    # A raw file has no extension to name its format by, so the format is said: -f rawvideo.
    if timeout 30 ffmpeg -loglevel error -f v4l2 -i /dev/video0 -frames:v 5 -f rawvideo -y "$work/camera.raw" \
            2>"$work/camera.log" && [ -s "$work/camera.raw" ]; then
        pass "b) ffmpeg -f v4l2 took five frames from /dev/video0 ($(stat -c %s "$work/camera.raw") bytes)"
    else
        fail "b) ffmpeg -f v4l2 could not read /dev/video0: $(head -3 "$work/camera.log" | tr '\n' ' ')"
    fi
fi

# ---- c) and d) the browsers --------------------------------------------------------------------------------------
judge() {   # judge <what> <lines-file>
    local what=$1 lines=$2 front back mic byid
    front=$(grep -c '^dev videoinput Phone front camera' "$lines")
    back=$(grep -c '^dev videoinput Phone back camera' "$lines")
    mic=$(grep -c '^dev audioinput Phone microphone' "$lines")
    byid=$(grep -c '^byid Phone .* camera.* granted' "$lines" || true)
    if [ "$front" -ge 1 ] && [ "$back" -ge 1 ] && [ "$mic" -ge 1 ]; then
        pass "$what lists the microphone and both cameras ($(grep -m1 '^granted audio' "$lines"))"
    else
        fail "$what lists $front/1 front camera, $back/1 back camera, $mic/1 microphone ($(grep -m1 '^enumerate' "$lines"); $(grep -m1 '^granted' "$lines" || grep -m1 '^grantedERR' "$lines" || echo 'nothing was granted'))"
        # What it said, whole: a camera that was not granted says why there (NotReadableError: another app has it,
        # NotFoundError: it was never listed, NotAllowedError: nobody answered the prompt, a timeout of our own).
        sed 's/^/     /' "$lines"
    fi
    # And each of them opens when it is the one asked for: the switch a person makes between the front and the back.
    if [ "${byid:-0}" -ge 2 ]; then
        pass "$what opens each camera by its own device id ($(grep '^byid ' "$lines" | tr '\n' ';' | sed 's/;$//; s/;/; /g'))"
    else
        fail "$what opened ${byid:-0}/2 cameras by their device id: $(grep '^byid ' "$lines" | tr '\n' ';' | sed 's/;$//; s/;/; /g')"
    fi
}

browser() {  # browser <name> <command...>
    local name=$1 pid rc; shift
    : >"$work/http.log"
    "$@" >"$work/$name.log" 2>&1 &
    pid=$!
    local i=0
    while [ $i -lt 90 ] && ! results | grep -q '^done '; do
        kill -0 "$pid" 2>/dev/null || break
        sleep 1; i=$((i + 1))
    done
    results >"$work/$name.lines"
    if grep -q '^done ' "$work/$name.lines"; then
        judge "$name)" "$work/$name.lines"
        [ "$verbose" = 1 ] && sed 's/^/     /' "$work/$name.lines"
    elif kill -0 "$pid" 2>/dev/null; then
        fail "$name) asked for the devices and got no list within 90 s: $(grep -m1 'enumerateERR' "$work/$name.lines" || echo 'nothing came back')"
    else
        wait "$pid"; rc=$?
        fail "$name) did not survive asking for the devices (exit $rc; its log is printed below)"
        tail -20 "$work/$name.log" | sed 's/^/     /'
    fi
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    return 0
}

if [ -x /usr/bin/google-chrome-stable ] && [ -x /opt/google/chrome/google-chrome ]; then
    # The wrapper (xdesk-core) is what the menu starts; --no-sandbox is its flag. The permission prompt has nobody to
    # answer it here, and Chrome hides every label until it is granted: the fake UI answers it, as a user would.
    browser "c" /usr/bin/google-chrome-stable --headless=new --use-fake-ui-for-media-stream \
        --user-data-dir="$work/chrome-data" "$url"
else
    if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "c) Chrome or its wrapper is missing"; else note "c) Chrome or its wrapper is missing"; fi
fi

if need firefox "d) no Firefox (sudo apt install firefox): the second browser was not asked"; then
    mkdir -p "$work/firefox-profile"
    echo 'user_pref("media.navigator.permission.disabled", true);' >"$work/firefox-profile/user.js"
    # Firefox on Linux has two camera backends, and the PipeWire one gives a placeholder at best in this guest: PipeWire
    # has no camera nodes here (the cameras are V4L2 devices) and no camera portal, so with that backend Firefox lists
    # no camera at all. It is off by default; a file in the browser's own defaults that turns it on breaks d) without
    # anything being wrong with the device, so the reason is said here.
    for pref in /usr/lib/firefox/defaults/pref/*.js /etc/firefox/pref/*.js; do
        [ -e "$pref" ] || continue
        grep -qE 'allow-pipewire"[[:space:]]*,[[:space:]]*true' "$pref" 2>/dev/null &&
            note "d) $pref turns Firefox's PipeWire camera backend on, and this guest has no cameras on PipeWire:
    no camera can be listed until it is off (rm that file, or make it false)"
    done
    browser "d" firefox --headless --new-instance --no-remote --profile "$work/firefox-profile" "$url"
    for d in "$HOME/.config/mozilla/firefox"/*/minidumps "$HOME/.mozilla/firefox"/*/minidumps; do
        [ -d "$d" ] || continue
        fresh=$(find "$d" -name '*.extra' -newermt '-10 minutes' 2>/dev/null | head -1)
        [ -n "$fresh" ] && note "d) Firefox wrote a crash report just now: $fresh ($(grep -o '"MozCrashReason":"[^"]*"' "$fresh"))"
    done
fi

manual media/picture "the picture itself: colour, upright, not mirrored, above 720p (a human opens linux/camera/webcam-test.html)"

echo
if [ "$failures" -eq 0 ]; then
    echo "PASS — the phone's microphone and cameras are where the browsers look for them ($notes NOTE)."
    exit 0
fi
echo "$failures FAIL"
exit 1
