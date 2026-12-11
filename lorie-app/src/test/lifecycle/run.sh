#!/bin/sh
# The session's accounting, on a JVM (no device): sh lorie-app/src/test/lifecycle/run.sh
# SessionProcesses is a decision over a process table - what the app reads from /proc - so the tables a phone actually
# had can be replayed here: beta.48's black screen (an X server and the video helper of the desktop, no session of
# it), a whole desktop, and a stop. A "desktop" that is only an X server cannot be caught on a phone without waiting
# for it to happen again, which is why this is a check and not only an item of lifecycle-check.sh.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
checks=$(ls "$here"/com/termux/x11/*Check.java)
javac -nowarn -d "$out" "$here/../../main/java/com/termux/x11/SessionProcesses.java" $checks
for check in $checks; do
    name=$(basename "$check" .java)
    java -cp "$out" "com.termux.x11.$name"
    echo "$name ok"
done
