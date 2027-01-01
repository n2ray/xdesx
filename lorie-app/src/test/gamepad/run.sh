#!/bin/sh
# Exercise real layout and serialized UHID reports with a temporary file instead of a device.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../main/java/com/termux/x11
jar=${ANDROID_JAR:-${ANDROID_HOME:-/usr/lib/android-sdk}/platforms/android-34/android.jar}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
javac -nowarn -d "$out" -cp "$jar" "$here/../screenshare/android/util/Log.java" "$here"/../screenshare/org/json/*.java \
    "$src/GamepadBinding.java" "$src/GamepadLayout.java" "$src/GamepadHid.java" \
    "$src/GamepadGestures.java" "$here/com/termux/x11/GamepadGesturesCheck.java" \
    "$src/GamepadOutput.java" "$here/com/termux/x11/GamepadCheck.java"
java -cp "$out:$jar" com.termux.x11.GamepadCheck "$out/reports"
java -cp "$out:$jar" com.termux.x11.GamepadGesturesCheck
