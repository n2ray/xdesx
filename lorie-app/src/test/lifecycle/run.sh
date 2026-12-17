#!/bin/sh
# The session's accounting and the desktop's start, on a JVM (no device): sh lorie-app/src/test/lifecycle/run.sh
# SessionProcesses is a decision over a process table - what the app reads from /proc - so the tables a phone actually
# had can be replayed here: beta.48's black screen (an X server and the video helper of the desktop, no session of
# it), beta.50's two desktops started in the same second, a whole desktop, and a stop. DesktopState is the start and the
# end of the desktop, so the calls the app made within one second can be replayed too - 8 of them at once, 200 times.
# A desktop that is only an X server, or two of them over :19, cannot be caught on a phone without waiting for it to
# happen again, which is why this is a check and not only an item of lifecycle-check.sh.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
checks=$(ls "$here"/com/termux/x11/*Check.java)
classes=$(ls "$here"/../../main/java/com/termux/x11/DirectWindowQueue.java "$here"/../../main/java/com/termux/x11/DesktopExperiment.java "$here"/../../main/java/com/termux/x11/DesktopWindowMode.java "$here"/../../main/java/com/termux/x11/SessionProcesses.java "$here"/../../main/java/com/termux/x11/DesktopState.java)
javac -nowarn -d "$out" $classes $checks
for check in $checks; do
    name=$(basename "$check" .java)
    java -cp "$out" "com.termux.x11.$name"
    echo "$name ok"
done
