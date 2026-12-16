#!/bin/bash
# Runs linux/check/audio-check.sh against an isolated PipeWire + xdesk-audiod + a fake app (a VM without a phone).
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
./xdesk-audiod -v >/tmp/xdesk-audiod.log 2>&1 & APID=$!
sleep 0.5
# Mirror xdesk-session's default input on this fresh WirePlumber profile.
for i in $(seq 30); do
    pactl set-default-source xdesk-mic 2>/dev/null && break
    sleep 0.1
done
# The app primes the sink with three periods before playback starts.
python3 /tmp/fake-audio.py --seconds 1800 --out /tmp/ac-recv.wav --latency 25000 >/tmp/ac-fake.log 2>&1 & FPID=$!
sleep 0.5
# Check both initial idle and the transition back to idle after playback and recording.
# Even the 4 Hz microphone timer alone would cause about eight switches per two seconds.
switches() { awk '/^voluntary_ctxt_switches:/ {print $2}' "/proc/$APID/status"; }
check_idle() {
    local before after
    before=$(switches)
    sleep 2
    after=$(switches)
    if [ -z "$before" ] || [ -z "$after" ] || (( after - before > 5 )); then
        echo "FAIL idle audio main thread: voluntary switches $before -> $after in 2 s"
        return 1
    fi
    echo "PASS idle audio main thread: $((after - before)) voluntary switches in 2 s"
}
rc=0
check_idle || rc=1
echo "== check =="
PULSE_SERVER=$XDG_RUNTIME_DIR/pulse/native bash /tmp/audio-check.sh "$@" || rc=$?
check_idle || rc=1
echo "== exit $rc =="
kill $FPID $APID $WPPID $PULPID $PWPID 2>/dev/null
exit $rc
