#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
src="$here/../../main/java/com/termux/x11"
javac -d "$out" "$src/CaptureQueue.java" "$src/CaptureLease.java" "$here/CaptureQueueCheck.java"
java -ea -cp "$out" com.termux.x11.CaptureQueueCheck
