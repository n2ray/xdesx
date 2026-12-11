#!/bin/bash
# Runs linux/check/audio-check.sh against an isolated PipeWire + xdesx-audiod + a fake app (a VM without a phone).
set -u
export XDG_RUNTIME_DIR=$(mktemp -d /tmp/fac-rt.XXXXXX)
export XDG_STATE_HOME=$(mktemp -d /tmp/fac-state.XXXXXX)
chmod 700 "$XDG_RUNTIME_DIR"
unset PULSE_SERVER
cd /tmp
export TMPDIR=${TMPDIR:-$HOME/audio-test}
mkdir -p "$TMPDIR"
pipewire >/tmp/ac-pw.log 2>&1 & PWPID=$!
for i in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/pipewire-0" ] && break; sleep 0.1; done
wireplumber >/tmp/ac-wp.log 2>&1 & WPPID=$!
pipewire-pulse >/tmp/ac-pulse.log 2>&1 & PULPID=$!
sleep 1.5
./xdesx-audiod -v >/tmp/xdesx-audiod.log 2>&1 & APID=$!
sleep 0.5
# the app: 10 s of credits and a latency report every 250 ms
python3 /tmp/fake-audio.py --seconds 1800 --out /tmp/ac-recv.wav --latency 25000 >/tmp/ac-fake.log 2>&1 & FPID=$!
sleep 0.5
echo "== check =="
PULSE_SERVER=$XDG_RUNTIME_DIR/pulse/native bash /tmp/audio-check.sh "$@"
rc=$?
echo "== exit $rc =="
kill $FPID $APID $WPPID $PULPID $PWPID 2>/dev/null
exit $rc
