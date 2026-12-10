#!/bin/bash
# The phone's microphone and cameras where a browser looks for them. It needs no display: the browsers run headless,
# the portal is reached over the session bus, and both answers come back as text over 127.0.0.1. It runs in the
# desktop's terminal or over SSH, writes only into $TMPDIR, and changes nothing (except that the portal may put its
# "use the camera?" question on the desktop, once per session - see b).
#
#   a) the graph: PipeWire has the phone's microphone as a source and both cameras as Video/Source nodes with
#      media.role Camera (what the camera portal and both browsers enumerate by), and the Pulse socket answers at
#      $XDG_RUNTIME_DIR/pulse/native, the place every Pulse client looks without being told
#   b) the camera portal sees the cameras (IsCameraPresent) and gives out a PipeWire connection (OpenPipeWireRemote)
#   c) Google Chrome - xdesk-core's wrapper, the one the menu starts - lists the microphone and both cameras
#   d) Firefox lists the same and is still alive afterwards: its camera path is the portal's, and a browser that goes
#      away there has failed the must-have whether or not it left a crash report
#
# Usage: bash media-check.sh [-v]     (-v prints what the browsers reported)
set -u

work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-media-check.XXXXXX")
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0
denied=0
server= chrome= firefox=

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }

cleanup() {
    [ -n "$server" ] && kill "$server" 2>/dev/null
    [ -n "$chrome" ] && kill "$chrome" 2>/dev/null
    [ -n "$firefox" ] && kill "$firefox" 2>/dev/null
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

# The session's own environment (xdesk-session writes it at every start): the runtime directory, the session bus, the
# display. Over SSH there is none of it, and b) needs the bus.
[ -r /tmp/xdesk-env ] && . /tmp/xdesk-env >/dev/null 2>&1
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
  try {
    const d = await race(navigator.mediaDevices.enumerateDevices(), 15000, 'enumerate');
    send('enumerate ' + d.length);
    for (const x of d) send('dev ' + x.kind + ' ' + (x.label || '(no label)'));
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
cameras=$(pw-dump 2>/dev/null | grep -c '"media.role": "Camera"')
if [ "$cameras" -ge 2 ]; then
    pass "a) PipeWire has both cameras (Video/Source, media.role Camera)"
else
    fail "a) $cameras camera nodes in the graph, expected 2: xdesk-camera is not running, or not in this graph"
fi
if [ -S "$XDG_RUNTIME_DIR/pulse/native" ]; then
    pass "a) the Pulse socket is where every client looks for it ($XDG_RUNTIME_DIR/pulse/native)"
else
    fail "a) no Pulse socket at $XDG_RUNTIME_DIR/pulse/native: only clients told PULSE_SERVER would have sound"
fi

# ---- b) the camera portal ---------------------------------------------------------------------------------------
portal() {
    timeout 20 gdbus call --session --dest org.freedesktop.portal.Desktop \
        --object-path /org/freedesktop/portal/desktop "$@" 2>&1
}
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
    note "b) no session bus here: the portal cannot be asked (the desktop terminal has one, SSH does not)"
else
    present=$(portal --method org.freedesktop.DBus.Properties.Get org.freedesktop.portal.Camera IsCameraPresent)
    case "$present" in
        *true*) pass "b) the camera portal reports a camera present" ;;
        *false*) fail "b) the camera portal says no camera is present, though the graph has $(echo "$cameras")" ;;
        *) fail "b) the camera portal does not answer: $(echo "$present" | head -1)" ;;
    esac
    remote=$(portal --method org.freedesktop.portal.Camera.OpenPipeWireRemote "{}")
    case "$remote" in
        *handle*) pass "b) the portal hands out a PipeWire connection for the cameras" ;;
        *"Permission denied"*)
            denied=1
            note "b) the camera permission has not been answered in this session: accept the portal's dialog on the desktop once (desk.sh -camera does), then run this again" ;;
        *) fail "b) OpenPipeWireRemote failed: $(echo "$remote" | head -1)" ;;
    esac
fi

# ---- c) and d) the browsers --------------------------------------------------------------------------------------
judge() {   # judge <what> <lines-file>
    local what=$1 lines=$2 front back mic
    front=$(grep -c '^dev videoinput Phone front camera' "$lines")
    back=$(grep -c '^dev videoinput Phone back camera' "$lines")
    mic=$(grep -c '^dev audioinput Phone microphone' "$lines")
    if [ "$front" -ge 1 ] && [ "$back" -ge 1 ] && [ "$mic" -ge 1 ]; then
        pass "$what lists the microphone and both cameras"
    elif [ "$denied" = 1 ]; then
        note "$what lists $front/1 front camera, $back/1 back camera, $mic/1 microphone: the camera permission was not answered this session"
    else
        fail "$what lists $front/1 front camera, $back/1 back camera, $mic/1 microphone ($(grep -m1 '^enumerate' "$lines"))"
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

if [ -x /usr/bin/google-chrome-stable ]; then
    # The wrapper (xdesk-core) is what the menu starts; --no-sandbox and WebRtcPipeWireCamera are its flags
    browser "c" /usr/bin/google-chrome-stable --headless=new --user-data-dir="$work/chrome-data" "$url"
else
    note "c) no Google Chrome installed: sudo apt install google-chrome-stable"
fi

if command -v firefox >/dev/null 2>&1; then
    mkdir -p "$work/firefox-profile"
    browser "d" firefox --headless --new-instance --no-remote --profile "$work/firefox-profile" "$url"
    for d in "$HOME/.config/mozilla/firefox"/*/minidumps "$HOME/.mozilla/firefox"/*/minidumps; do
        [ -d "$d" ] || continue
        fresh=$(find "$d" -name '*.extra' -newermt '-10 minutes' 2>/dev/null | head -1)
        [ -n "$fresh" ] && note "d) Firefox wrote a crash report just now: $fresh ($(grep -o '"MozCrashReason":"[^"]*"' "$fresh"))"
    done
else
    note "d) no Firefox installed: sudo apt install firefox"
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "PASS — the phone's microphone and cameras are where the browsers look for them ($notes NOTE)."
    exit 0
fi
echo "$failures FAIL"
exit 1
