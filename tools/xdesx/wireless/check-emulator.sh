#!/bin/sh
# Use a disposable Android 12+ ARM64 emulator with the matching standalone debug APK already installed.
# This test uses loopback only. No pairing with the system or access to saved keys.
set -eu
cd "$(dirname "$0")/../../.."
case "${ANDROID_SERIAL:-}" in
    emulator-[0-9]*) ;;
    *) echo "Select a disposable emulator with ANDROID_SERIAL" >&2; exit 1 ;;
esac
test "$(adb shell getprop ro.kernel.qemu | tr -d '\r')" = 1 ||
    test "$(adb shell getprop ro.boot.qemu | tr -d '\r')" = 1
test "$(adb shell getprop ro.build.version.sdk | tr -d '\r')" -ge 31
test "$(adb shell getprop ro.product.cpu.abi | tr -d '\r')" = arm64-v8a
pkg=io.github.n2ray.xdesx
base=$(adb shell pm path "$pkg" | tr -d '\r' | sed -n 's/^package://p' | head -1)
lib=$(adb shell dumpsys package "$pkg" | tr -d '\r' | sed -n 's/^ *legacyNativeLibraryDir=//p' | head -1)
test -n "$base" && test -n "$lib" || { echo "Missing installed APK" >&2; exit 1; }
sdk="$ANDROID_HOME/platforms/android-37.0/android.jar"
classes=lorie-app/build/intermediates/javac/standaloneDebug/compileStandaloneDebugJavaWithJavac/classes
out=$(mktemp -d)
remote=/data/local/tmp/xdesx-paircheck-$$.jar
trap 'adb shell rm -f "$remote" || true; rm -rf "$out"' EXIT
javac --release 11 -cp "$sdk:$classes" -d "$out" tools/xdesx/wireless/*.java
d8 --min-api 30 --lib "$sdk" --classpath "$classes" --output "$out/test.jar" \
    "$out"/com/termux/x11/*.class "$out"/io/github/muntashirakon/adb/*.class
adb push "$out/test.jar" "$remote" >/dev/null
adb shell "CLASSPATH=$remote:$base timeout 30 app_process / com.termux.x11.WirelessTlsCheck"
adb shell "CLASSPATH=$remote:$base timeout 30 app_process -Djava.library.path=$lib/arm64:$base!/lib/arm64-v8a / io.github.muntashirakon.adb.PairingCheck"
