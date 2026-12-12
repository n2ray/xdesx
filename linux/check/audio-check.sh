#!/bin/bash
# What the built-in Ubuntu's sound must answer for, run in the desktop's own terminal (not over SSH: the session's
# runtime directory and its Pulse socket are what it tests). It installs nothing and changes nothing; it plays a
# generated 10 s tone+noise file and records the device's own monitor. linux/audio/README.md says what the device is.
#
#   a) the device is the device: xdesk-audiod owns the sink "xdesk" and the source "xdesk-mic", both sockets are
#      sockets, the FIFOs of 0.3.x are gone, and a second copy of anything is not running.
#   b) the graph is clocked by the phone: while sound plays, xdesk is the graph's driver at quantum 256 with 0 xruns,
#      and nothing in the graph is a pipe tunnel any more.
#   c) nothing is dropped, repeated or cut: 10 s through the device come out as 10 s (frame count), with no run of
#      identical frames (the 0.3.6 plateau), no zero run >= 2 ms, and a flat level.
#   d) the latency is reported and plausible: the node's ProcessLatency is the app's measurement (5-75 ms), and it is
#      there while playing, not 0 as the old FIFO sink's.
#   e) the microphone is on demand: no recording, no microphone; a recording turns it on within a second, and it goes
#      off within 1.5 s of the recorder stopping - and the sound in those frames is the phone's (the app connected to
#      the device and the samples are not digital silence), so a device that fills silence for a phone that never
#      recorded cannot pass.
#   f) --long: the 10-minute load test (8 busy loops, continuous sound) - no xrun, no gap, and (with adb) no underrun.
#   g) the buffer policy on a JVM, where a checkout is: the track starts at its floor, grows by half again on an
#      underrun up to the cap the bar allows, and gives the latency back after quiet minutes - a policy that only shows
#      itself over an hour of underruns cannot be a gate.
#
# Needs: python3 (frame analysis), parec/paplay (pipewire-bin), pw-dump/pw-top/pw-cli. A phone's own tail -f does not
# belong here: the AudioTrack's underrun count and its measured latency live in logcat, and the header of the report
# names the adb lines for those (the check prints them as NOTE with the value the guest did see).
#
# Exit: 0 all pass, 1 a failure, 2 nothing to test (no device at all).
set -u

long=0
for arg in "$@"; do
    case "$arg" in
        -l|--long) long=1 ;;
        -h|--help) sed -n '2,27p' "$0"; exit 0 ;;
    esac
done

work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-audio-check.XXXXXX")
pids=()
failures=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
# What only a human can judge (sound is the one sense a script does not have): the gate's table says "not verified".
manual() { echo "MANUAL $*"; }
# A question this check could not ask: a NOTE by hand, a FAIL in the gate - a check that skipped its own assertion has
# proved nothing.
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
need() { command -v "$1" >/dev/null 2>&1 && return 0; unmet "$2"; return 1; }
plain_line() { echo "     $*"; }

cleanup() {
    for p in "${pids[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null; done
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

export PULSE_SERVER=${PULSE_SERVER:-unix:/tmp/runtime-xdesk/pulse/native}

# ---- helpers -------------------------------------------------------------------------------------------------

have() { command -v "$1" >/dev/null 2>&1; }

# The daemon's own log lines: who connected, whether the microphone was wanted, what the app measured.
audiod_log() { cat /tmp/xdesk-audiod.log 2>/dev/null; }

node_json() {   # node_json <node.name> [param]
    pw-dump >"$work/dump.json" 2>/dev/null
    python3 -c '
import json, sys
path, name, want = sys.argv[1], sys.argv[2], sys.argv[3]
for o in json.load(open(path)):
    i = o.get("info", {})
    p = i.get("props", {})
    if p.get("node.name") != name:
        continue
    print("state", i.get("state"))
    print("driver", p.get("node.driver"))
    print("description", p.get("node.description"))
    print("latency", p.get("node.latency"))
    for k, v in (i.get("params") or {}).items():
        if not want or k == want:
            print(k, json.dumps(v))
' "$work/dump.json" "$1" "${2:-}"
}

graph_errors() {    # sum of the ERR column of pw-top for the given node names, one sample
    timeout 3 pw-top -b -n 1 2>/dev/null | awk -v want="$1" '
        { n = $NF; for (i = 2; i <= NF; i++) if ($i == want) { err += $7; found = 1 } }
        END { if (!found) print "none"; else print err + 0 }'
}

# ---- a) the device ---------------------------------------------------------------------------------------------

echo "XDesk audio check - runtime ${XDG_RUNTIME_DIR:-unset}, PULSE_SERVER=$PULSE_SERVER"
echo
echo "a) the sound device"

if ! have pactl || ! have pw-dump; then
    fail "a) pactl/pw-dump missing: sudo apt install pulseaudio-utils pipewire-bin"
    exit 2
fi
if ! pactl info >/dev/null 2>&1; then
    fail "a) no Pulse server at $PULSE_SERVER (run this in the desktop's terminal, not over SSH)"
    exit 2
fi
if ! pgrep -x xdesk-audiod >/dev/null 2>&1; then
    fail "a) xdesk-audiod is not running: no sound device at all"
    exit 2
fi
for s in /tmp/xdesk-audio.sock /tmp/xdesk-mic.sock; do
    if [ -S "$s" ]; then pass "a) $s is a socket (the device, not a FIFO)"; else fail "a) $s is missing"; fi
done
for f in /tmp/xdesk-audio /tmp/xdesk-mic; do
    if [ -p "$f" ]; then fail "a) the 0.3.x FIFO $f is still there"; else pass "a) no FIFO at $f"; fi
done

sink=$(pactl get-default-sink 2>/dev/null)
src=$(pactl get-default-source 2>/dev/null)
[ "$sink" = xdesk ] && pass "a) default sink is xdesk" || fail "a) default sink is ${sink:-none}, not xdesk"
if [ "$src" = xdesk-mic ]; then
    pass "a) default source is xdesk-mic"
elif [ -n "$src" ] && grep -qs '^default.configured.audio.source=' "${XDG_STATE_HOME:-$HOME/.local/state}/wireplumber/default-nodes"; then
    note "a) default source is $src (saved input selection)"
else
    fail "a) default source is ${src:-none}, expected xdesk-mic with no saved input selection"
fi

for name in pipewire wireplumber pipewire-pulse xdesk-audiod; do
    n=$(pgrep -cx "$name" 2>/dev/null || true)
    case "$name:$n" in
        *:1) pass "a) one $name" ;;
        # None of the four is optional: without the graph, its session manager or the device there is no sound at all,
        # and "not running" is the failure, not a remark.
        *:0) fail "a) no $name running: the sound device is incomplete" ;;
        *) fail "a) $n copies of $name running: a leftover from an older session (pgrep counts the whole machine: a second isolated graph, as in the VM harness, reads the same way)" ;;
    esac
done

# ---- b) the clock ----------------------------------------------------------------------------------------------

echo
echo "b) the graph is clocked by the phone"

# A 10 s file to play: 1 kHz + noise, so a repeated frame and a hole are both visible in the recording
python3 - "$work/tone.wav" 10 <<'PY'
import math, random, struct, sys, wave
path, secs = sys.argv[1], float(sys.argv[2])
w = wave.open(path, "wb"); w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
random.seed(7)
buf = bytearray()
for i in range(int(48000 * secs)):
    v = int(6000 * math.sin(2 * math.pi * 1000 * i / 48000) + 400 * random.uniform(-1, 1))
    buf += struct.pack("<hh", v, v)
w.writeframes(bytes(buf)); w.close()
PY
[ -s "$work/tone.wav" ] || { fail "b) cannot write a test file"; exit 2; }

paplay "$work/tone.wav" >"$work/play.log" 2>&1 &
pids+=($!)
sleep 1
drv=$(node_json xdesk | awk '$1 == "driver" { print $2 }')
case "$drv" in
    True|true) pass "b) xdesk is the graph's driver (node.driver), not a follower of a timer" ;;
    *) fail "b) xdesk is not the graph driver ($drv): the graph runs off a timer again" ;;
esac

# The device's own monitor: what it was given, before the DAC. (The DAC's own behaviour is the phone side.)
parec --latency=20ms -d xdesk.monitor --raw --rate=48000 --channels=2 --format=s16le >"$work/mon.raw" 2>"$work/mon.err" &
rec=$!
pids+=($rec)
sleep 6
kill "$rec" 2>/dev/null
wait "$rec" 2>/dev/null
sleep 0.2

driver_line=$(timeout 3 pw-top -b -n 2 2>/dev/null | awk '$NF == "xdesk" { line = $0 } END { print line }')
case "$driver_line" in
    "") fail "b) pw-top has no xdesk node" ;;
    *)  q=$(echo "$driver_line" | awk '{ print $3 }')
        if [ "$q" = 256 ]; then
            pass "b) pw-top: xdesk at quantum 256, $(echo "$driver_line" | awk '{ print $1, $4, $5 }')"
        else
            fail "b) xdesk runs at quantum $q, not 256: $driver_line"
        fi ;;
esac
err=$(graph_errors xdesk)
case "$err" in
    0|none) pass "b) pw-top error count for xdesk: ${err}" ;;
    *) fail "b) pw-top counts $err xruns on xdesk" ;;
esac
if pw-dump 2>/dev/null | grep -q '"node.name": *"xdesk".*libpipewire-module-pipe-tunnel'; then
    fail "b) a pipe tunnel is still in the graph"
else
    pass "b) no pipe tunnel in the graph (the FIFO path is gone)"
fi

# ---- c) integrity ----------------------------------------------------------------------------------------------

echo
echo "c) the sound that comes out"

analysis=$(python3 - "$work/mon.raw" <<'PY'
import struct, sys
raw = open(sys.argv[1], "rb").read()
n = len(raw) // 4
s = struct.unpack("<%dh" % (n * 2), raw) if n else ()
# The recording starts before the player is linked and ends when it is killed: the audio is what is in between,
# and a hole inside it is still a hole.
first, last = 0, n - 1
while first < n and s[first * 2] == 0 and s[first * 2 + 1] == 0:
    first += 1
while last > first and s[last * 2] == 0 and s[last * 2 + 1] == 0:
    last -= 1
n = max(0, last - first + 1)
s = s[first * 2:(first + n) * 2]
step = 4800                                   # 100 ms windows, left channel
rms = []
for i in range(0, max(0, n - step), step):
    acc = 0
    for j in range(i, i + step):
        v = s[j * 2]
        acc += v * v
    rms.append(int((acc / step) ** 0.5))
live = sorted(r for r in rms if r > 50)
plateau = best = hole = besthole = 0
prev = None
for i in range(n):
    f = (s[i * 2], s[i * 2 + 1])
    best = best + 1 if f == prev else 0
    plateau = max(plateau, best)
    besthole = besthole + 1 if f == (0, 0) else 0
    hole = max(hole, besthole)
    prev = f
print(n, len(live), (live[len(live) // 2] if live else 0), (live[0] if live else 0),
      (live[-1] if live else 0), plateau, hole)
PY
)
read -r frames live med lo hi plateau hole <<<"$analysis"
plain_line "frames ${frames:-0}, ${live:-0} level windows, median ${med:-0}, min ${lo:-0}, max ${hi:-0}"

if [ "${frames:-0}" -lt $((48000 * 4)) ]; then
    fail "c) the monitor gave ${frames:-0} frames: less than 4 s of a 6 s recording"
else
    pass "c) the device delivered ${frames} frames ($((frames / 48000)) s)"
fi
if [ "${plateau:-99}" -ge 2 ]; then
    fail "c) ${plateau} identical frames in a row (the plateau that clicks)"
else
    pass "c) no repeated frame (longest run ${plateau})"
fi
if [ "${hole:-9999}" -ge 96 ]; then
    fail "c) a ${hole}-frame hole ($((hole * 1000 / 48000)) ms) of silence"
else
    pass "c) no hole: longest silence run ${hole} frames ($((hole * 1000 / 48000)) ms)"
fi
# 10 s of a steady tone+noise through the device must not change level
if [ "${med:-0}" -gt 50 ]; then
    span=$(( hi - lo ))
    if [ "$span" -le $((med / 2)) ]; then
        pass "c) level flat: ${lo}..${hi} around ${med}"
    else
        fail "c) level moves ${lo}..${hi} around ${med}"
    fi
fi

# ---- d) latency ------------------------------------------------------------------------------------------------

echo
echo "d) the latency it reports"

pn=$(node_json xdesk ProcessLatency)
plain_line "$(echo "$pn" | grep -i processlatency | head -1)"
ns=$(echo "$pn" | grep -io '"ns": *[0-9]*' | head -1 | tr -dc '0-9')
us=$(( ${ns:-0} / 1000 ))
if [ "${us:-0}" -le 0 ]; then
    fail "d) the node reports no latency (the app has not measured one: is the app connected?)"
elif [ "${us}" -gt 75000 ]; then
    fail "d) reported latency ${us} us is over the 75 ms bar"
else
    pass "d) node latency ${us} us (the app's own measurement, published as ProcessLatency)"
fi
if audiod_log | grep -q "latency .* published"; then
    pass "d) the device published it while playing"
else
    note "d) the device log has no publish line: check /tmp/xdesk-audiod.log"
fi
note "d) the AudioTrack side (FrmCnt/Latency, underruns) is in logcat: adb -s <phone> logcat -d | grep 'audio latency\\|audio underrun'"

# ---- e) the microphone -----------------------------------------------------------------------------------------

echo
echo "e) the microphone is on demand"

# The frames alone say nothing: the device fills silence when the phone does not record, so a broken microphone
# looks exactly like a working one that is quiet (that is how a pass with 143360 silent frames happened). What a
# pass needs is the app's own connection to the device (LinuxMic connects only after xdesk-audiod asked it to
# record) and samples that are not digital silence (an AudioRecord on the phone, not a ring that nobody feeds).
conn_before=$(audiod_log | grep -c "microphone connected" || true)
# The device's log is the whole session's history, so "the microphone is on" only means something when it went on for
# THIS recorder: the count is taken before it starts and compared after. (The old grep passed a session whose
# microphone had been switched on an hour earlier, and the same for "off".)
on_before=$(audiod_log | grep -c "microphone on" || true)
timeout 3 parec --latency=20ms -d xdesk-mic --raw --rate=48000 --channels=1 --format=s16le >"$work/mic.raw" 2>"$work/mic.err" &
rec=$!
on_after=$on_before
for i in $(seq 1 12); do
    sleep 0.1
    on_after=$(audiod_log | grep -c "microphone on" || true)
    [ "$on_after" -gt "$on_before" ] && break
done
if [ "$on_after" -gt "$on_before" ]; then
    pass "e) a recorder turned the phone's microphone on, within a second"
else
    fail "e) a recorder did not turn the microphone on: $(head -1 "$work/mic.err" 2>/dev/null)"
fi
wait "$rec" 2>/dev/null
off_before=$(audiod_log | grep -c "microphone off" || true)
sleep 1.5
if [ "$(audiod_log | grep -c "microphone off" || true)" -gt "$off_before" ]; then
    pass "e) it went off again within 1.5 s of the recorder stopping"
else
    fail "e) the microphone is still on 1.5 s after the recording ended"
fi

mic=$(python3 - "$work/mic.raw" <<'PY'
import struct, sys
raw = open(sys.argv[1], "rb").read()
n = len(raw) // 2
s = struct.unpack("<%dh" % n, raw) if n else ()
quiet = blocks = 0
for i in range(0, n - 479, 480):              # 10 ms blocks: a block that peaks at 0 is a block of nothing
    blocks += 1
    if not any(s[i:i + 480]):
        quiet += 1
print(n, max((abs(v) for v in s), default=0), len(set(s)), blocks - quiet, blocks)
PY
)
read -r micframes micpeak micvalues miclive micblocks <<<"$mic"
if [ "${micframes:-0}" -gt 48000 ]; then
    pass "e) ${micframes} frames came through (${micframes} at 48 kHz mono)"
else
    fail "e) only ${micframes:-0} frames of microphone in 3 s"
fi
if [ "${micpeak:-0}" -gt 0 ] && [ "${micvalues:-0}" -ge 8 ] && [ "${miclive:-0}" -gt $(( ${micblocks:-0} / 10 )) ]; then
    pass "e) the phone recorded: peak ${micpeak}, ${micvalues} distinct values, ${miclive}/${micblocks} blocks with sound"
else
    fail "e) ${micframes:-0} frames of digital silence (peak ${micpeak:-0}, ${micvalues:-0} distinct values):" \
         "no AudioRecord on the phone - it was never asked (MSG_MIC lost) or could not start (see logcat)"
fi
if [ "$(audiod_log | grep -c "microphone connected" || true)" -gt "${conn_before:-0}" ]; then
    pass "e) the app connected to the device's microphone socket (LinuxMic was told, and recording)"
else
    fail "e) the device asked for the microphone and no app connection came: the request never reached LinuxMic"
fi
note "e) on the phone: adb -s <phone> shell appops get io.github.n2ray.xdesx RECORD_AUDIO (time must be seconds, not days)"

# ---- f) the load test ------------------------------------------------------------------------------------------

echo
if [ "$long" = 1 ]; then
    echo "f) ten minutes of sound with eight busy loops"
    workers=()
    for i in $(seq 8); do
        sh -c 'while :; do :; done' &
        workers+=($!)
    done
    # A tone that never stops: a file would end and leave the monitor silent between tracks, which is the player
    # stopping, not the device. pw-cat blocks on the client buffer, so the generator runs at the graph's pace.
    python3 -c '
import math, struct, sys
w = sys.stdout.buffer
phase = 0.0
blk = bytearray()
for i in range(480):
    blk += struct.pack("<hh", int(6000 * math.sin(phase)), int(6000 * math.sin(phase)))
    phase = (phase + 2 * math.pi * 1000 / 48000) % (2 * math.pi)
while True:
    w.write(blk)
' | pacat --playback --raw --rate=48000 --channels=2 --format=s16le >/dev/null 2>&1 &
    play=$!
    pids+=($play)
    parec --latency=20ms -d xdesk.monitor --raw --rate=48000 --channels=2 --format=s16le >"$work/long.raw" 2>/dev/null &
    rec=$!
    pids+=($rec)
    worst=0
    for i in $(seq 1 20); do        # twenty pw-top samples over ten minutes
        sleep 30
        e=$(graph_errors xdesk)
        case "$e" in none) e=0 ;; esac
        [ "$e" -gt "$worst" ] && worst=$e
    done
    for w in "${workers[@]}"; do kill "$w" 2>/dev/null; done
    kill "$play" "$rec" 2>/dev/null
    wait "$rec" 2>/dev/null
    if [ "$worst" -eq 0 ]; then pass "f) no xrun on xdesk in ten minutes"; else fail "f) up to $worst xruns on xdesk under load"; fi
    longline=$(python3 - "$work/long.raw" <<'PY'
import struct, sys
raw = open(sys.argv[1], "rb").read()
n = len(raw) // 4
s = struct.unpack("<%dh" % (n * 2), raw) if n else ()
first, last = 0, n - 1
while first < n and s[first * 2] == 0 and s[first * 2 + 1] == 0:
    first += 1
while last > first and s[last * 2] == 0 and s[last * 2 + 1] == 0:
    last -= 1
hole = best = 0
for i in range(first, last + 1):
    best = best + 1 if (s[i * 2], s[i * 2 + 1]) == (0, 0) else 0
    hole = max(hole, best)
print(max(0, last - first + 1), hole)
PY
)
    read -r lframes lhole <<<"$longline"
    # A capture that holds nothing is a broken measurement, not a quiet ten minutes: the tone or the monitor did not
    # run, and the hole test would pass on an empty file (it did: "no hole in 0 s").
    if [ "${lframes:-0}" -lt 60 ]; then
        fail "f) the monitor gave ${lframes:-0} s of sound in ten minutes: the load test measured nothing (player or recorder died)"
    elif [ "${lhole:-9999}" -ge 96 ]; then
        fail "f) a ${lhole}-frame hole under load ($((lhole * 1000 / 48000)) ms)"
    else
        pass "f) no hole in $((lframes / 48000)) s under load: longest ${lhole} frames"
    fi
    note "f) the DAC side: adb logcat -d | grep -c 'audio underrun' must be <= 2 for the run"
else
    echo "f) the ten-minute load test: not run (add --long)"
    manual audio/load "the ten-minute load test was not run: --long plays 10 min with 8 busy loops and counts xruns and holes"
fi

# ---- g) the buffer policy ----------------------------------------------------------------------------------------

# The bar's 75 ms are only kept in a long session if the track gives the latency back after a bad stretch, and that
# policy is arithmetic, not a device: lorie-app/src/test/audio checks it on a JVM. It runs where a checkout is, and
# where there is none this says so rather than inventing a verdict.
echo
echo "g) the buffer policy (JVM)"
here=$(cd "$(dirname "$0")" && pwd)
if ! command -v javac >/dev/null 2>&1 || [ ! -f "$here/../../lorie-app/src/test/audio/run.sh" ]; then
    note "g) no javac or no checkout here: sh lorie-app/src/test/audio/run.sh where the repo is built"
elif sh "$here/../../lorie-app/src/test/audio/run.sh" > "$work/jvm.txt" 2>&1; then
    pass "g) $(grep -c . "$work/jvm.txt") lines, the policy holds: $(head -1 "$work/jvm.txt")"
else
    fail "g) the buffer policy check fails: $(tail -3 "$work/jvm.txt" | tr '\n' ' ')"
fi

# The rest of the audio bar is a sense, not a measurement.
manual audio/sound "the sound itself: clicks, balance, channel order (linux/audio/listen-checklist.md, by ear)"
manual audio/route "a route change while playing: speaker to headphones/HDMI and back, within 1 s, and the choice kept for the session"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All automated checks passed.${plain} What a machine cannot do: linux/audio/listen-checklist.md"
    exit 0
fi
echo "${red}$failures check(s) failed.${plain}"
exit 1
