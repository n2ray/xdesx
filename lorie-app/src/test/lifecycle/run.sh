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
src="$here/../../main/java/com/termux/x11"
classes=$(ls "$src/PanelViewport.java" "$src/ResizeStep.java" "$src/KeyRoute.java" "$src/DeviceRoutes.java" "$src/MacPasswordMask.java" "$src/PhantomMonitor.java" "$src/DesktopWatch.java" "$src/MemoryPressure.java" "$src/WiredViewerRetry.java" \
    "$src/InjectorCaller.java" "$src/PairingNotifications.java" "$src/RuntimePermissions.java" "$src/DirectWindowQueue.java" \
    "$src/DesktopExperiment.java" "$src/SessionProcesses.java" "$src/DesktopState.java" "$src/WebAddress.java" "$src/ReleaseTag.java")
javac -nowarn -d "$out" $classes $checks
for check in $checks; do
    name=$(basename "$check" .java)
    java -cp "$out" "com.termux.x11.$name"
    echo "$name ok"
done

# Compile the injector's surface ownership logic against isolated display doubles.
javac -d "$out" "$src/DisplaySurfaces.java" "$here"/../../../../tools/xdesx/display-surfaces/*.java
java -ea -cp "$out" com.termux.x11.DisplaySurfacesCheck
