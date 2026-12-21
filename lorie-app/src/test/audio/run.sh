#!/bin/sh
# The JVM audio buffer policy and isolated session startup (no device): sh lorie-app/src/test/audio/run.sh
# AudioBuffer is plain arithmetic - what the AudioTrack holds, which is what a stream's latency is made of - so this
# needs no android.jar, only javac. It is checked here rather than on the phone because a policy that only shows itself
# over an hour of underruns cannot be a gate: every *Check.java here runs, so a new check needs no line in this script.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
checks=$(ls "$here"/com/termux/x11/*Check.java)
javac -nowarn -d "$out" "$here/../../main/java/com/termux/x11/AudioBuffer.java" "$here/../../main/java/com/termux/x11/LinuxPcm.java" "$here/../../main/java/com/termux/x11/MediaStrategy.java" $checks
for check in $checks; do
    name=$(basename "$check" .java)
    java -cp "$out" "com.termux.x11.$name"
    echo "$name ok"
done
python3 "$here/session.py"
