#!/bin/sh
# The hardware keys DesktopInput sends to X, on a JVM with stand-ins for Android: sh lorie-app/src/test/keys/run.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
app=$here/../../main/java/com/termux/x11
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
javac -nowarn -d "$out" $(find "$here/android" "$here/com" -name '*.java') \
    "$app/ScreenShareInput.java" "$app/DesktopInput.java" "$app/KeySequence.java" "$app/InputSink.java" "$app/Router.java" "$app/KeyProfiles.java" "$app/WebTouch.java" "$app/DesktopGestures.java" \
    "$here/../../../../lorie/src/main/java/com/termux/x11/input/InputStub.java" \
    "$here"/../../../../input-core/src/main/java/io/github/n2ray/xdesx/input/*.java
java -cp "$out" com.termux.x11.ScreenShareInputCheck
java -cp "$out" com.termux.x11.ShortcutKeysCheck
java -cp "$out" com.termux.x11.KeyRowCheck
java -cp "$out" com.termux.x11.KeyProfilesCheck
java -cp "$out" com.termux.x11.WebTouchCheck
