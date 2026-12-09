#!/bin/sh
# The screen-sharing receive checks, on a JVM (no device): sh lorie-app/src/test/screenshare/run.sh
# Everything in the screenshare package except its two Activities is compiled, so a new class cannot rot this again;
# what the package borrows from the app (Log, AudioRoute, ShareHub, TargetDisplay) is stubbed under this directory.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../main/java/com/termux/x11/screenshare
jar=${ANDROID_JAR:-${ANDROID_HOME:-/usr/lib/android-sdk}/platforms/android-34/android.jar}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
# The two Activities own the viewer's window and are not checks' business.
sources=$(ls "$src"/*.java | grep -v -e '/ScreenShareActivity\.java$' -e '/ScreenShareLoginActivity\.java$')
javac -nowarn -d "$out" -cp "$jar" \
    "$here/android/util/Log.java" "$here/com/termux/x11/AudioRoute.java" "$here/com/termux/x11/ShareHub.java" \
    "$here/com/termux/x11/TargetDisplay.java" $sources \
    "$here/com/termux/x11/screenshare/HevcPictureCheck.java" "$here/com/termux/x11/screenshare/FrameAssemblyCheck.java" \
    "$here/com/termux/x11/screenshare/SizingCheck.java"
java -cp "$out:$jar" com.termux.x11.screenshare.HevcPictureCheck && echo "HevcPictureCheck ok"
java -cp "$out:$jar" com.termux.x11.screenshare.SizingCheck
java -cp "$out:$jar" com.termux.x11.screenshare.FrameAssemblyCheck
