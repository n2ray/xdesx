#!/bin/sh
# The text bridge's decisions, on a JVM (no device): sh lorie-app/src/test/textbridge/run.sh
# 500 characters of Chinese, emoji, autocorrect, Enter, Tab and a click away through RemoteTextState and TextEdits
# (INPUT.md §5.3): the target must end up holding exactly what the phone holds.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
app=$here/../..            # lorie-app/src
core=$here/../../../../input-core/src/main/java
lorie=$here/../../../../lorie/src/main/java
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
javac -nowarn -d "$out" \
    "$app/main/java/com/termux/x11/WindowInputState.java" \
    "$here/com/termux/x11/WindowInputStateCheck.java" \
    "$lorie/com/termux/x11/input/KeyboardCtrl.java" \
    "$here/com/termux/x11/input/KeyboardCtrlCheck.java" \
    "$app/main/java/com/termux/x11/mac/RemoteTextState.java" \
    "$core/io/github/n2ray/xdesx/input/TextEdits.java" \
    "$here/com/termux/x11/mac/TextBridgeCheck.java"
java -cp "$out" com.termux.x11.mac.TextBridgeCheck
java -cp "$out" com.termux.x11.WindowInputStateCheck
java -cp "$out" com.termux.x11.input.KeyboardCtrlCheck
