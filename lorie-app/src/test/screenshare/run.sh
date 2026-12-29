#!/bin/sh
# The screen-sharing receive checks, on a JVM (no device): sh lorie-app/src/test/screenshare/run.sh
# Everything in the screenshare package except its two Activities is compiled, so a new class cannot rot this again;
# every *Check.java here runs, so a new check needs no line in this script. What the package borrows from the app
# (Log, AudioRoute, ShareHub, TargetDisplay, R) is stubbed under this directory, as is org.json: android.jar's classes
# are there, but every method in them throws at runtime. The assets are on the class path, so a check reads the same
# "screenshare/..." names the app does.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../main/java/com/termux/x11/screenshare
assets=$here/../../main/assets
jar=${ANDROID_JAR:-${ANDROID_HOME:-/usr/lib/android-sdk}/platforms/android-34/android.jar}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
# The two Activities own the viewer's window and are not the checks' business.
sources=$(ls "$src"/*.java | grep -v -e '/ScreenShareActivity\.java$' -e '/ScreenShareLoginActivity\.java$')
checks=$(ls "$here"/com/termux/x11/screenshare/*Check.java)
javac -nowarn -d "$out" -cp "$jar" \
    "$here/android/os/Process.java" "$here/android/util/Log.java" "$here/com/termux/x11/AudioRoute.java" "$here/com/termux/x11/ShareHub.java" \
    "$here/com/termux/x11/TargetDisplay.java" "$here/com/termux/x11/app/R.java" "$here"/org/json/*.java "$src/../mac/Passthrough.java" $sources $checks
for check in $checks; do
    name=$(basename "$check" .java)
    java -cp "$out:$jar:$assets" "com.termux.x11.screenshare.$name"
    echo "$name ok"
done
