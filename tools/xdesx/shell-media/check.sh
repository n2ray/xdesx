#!/bin/sh
# Usage after :lorie-app:compileStandaloneReleaseJavaWithJavac, on an idle Android 14+ AVD:
# ANDROID_SERIAL=emulator-5554 sh tools/xdesx/shell-media/check.sh
# Disposable AVD only. Run with adb and d8 on PATH. Changes the emulator's clipboard,
# opens Settings and briefly redirects output. Never run on a personal device.
set -eu
cd "$(dirname "$0")/../../.."
case "${ANDROID_SERIAL:-}" in
    emulator-[0-9]*) ;;
    *) echo "Select a disposable Android emulator with ANDROID_SERIAL" >&2; exit 1 ;;
esac
test "$(adb shell getprop ro.kernel.qemu | tr -d '\r')" = 1 ||
    test "$(adb shell getprop ro.boot.qemu | tr -d '\r')" = 1
test "$(adb shell getprop ro.build.version.sdk | tr -d '\r')" -ge 34
test "$(adb shell id -u | tr -d '\r')" = 2000

classes=lorie-app/build/intermediates/javac/standaloneRelease/compileStandaloneReleaseJavaWithJavac/classes
sdk="$ANDROID_HOME/platforms/android-37.0/android.jar"
out=$(mktemp -d)
remote=/data/local/tmp/xdesx-media-$$.jar
trap 'adb shell rm -f "$remote" || true; rm -rf "$out"' EXIT
# Framework signatures are only for javac/d8's classpath. Always exercise the actual OS classes.
stubs=shell-loader/stub/build/intermediates/javac/release/compileReleaseJavaWithJavac/classes
javac --release 11 -cp "$sdk:$classes:$stubs" -d "$out" tools/xdesx/shell-media/*Check.java
pkg="$classes/com/termux/x11"
d8 --min-api 30 --lib "$sdk" --classpath "$classes" --classpath "$stubs" --output "$out/test.jar" \
    "$out"/com/termux/x11/*.class "$pkg/DensityOverride.class" "$pkg/ShellClipboard.class" \
    "$pkg/AudioRouter.class" "$pkg/MediaStrategy.class" "$pkg/ShellText.class" "$pkg/TaskMover.class" \
    "$pkg/HdmiLaunch.class" "$pkg"/IXdesxWindowListener*.class "$pkg"/XdesxWindowRecents*.class \
    "$pkg"/KeyRoute*.class "$pkg"/XdesxTaskWatch*.class "$pkg"/PortraitLayout*.class \
     "$pkg/PanelFit.class" "$pkg/PanelViewport.class" \
    "$pkg/OutputCapture.class" "$pkg"/AppDisplay*.class "$pkg/ShellServices.class" "$pkg"/IPhysicalDisplays*.class
adb push "$out/test.jar" "$remote" >/dev/null
adb shell "CLASSPATH=$remote timeout 15 app_process / com.termux.x11.ShellMediaCheck"
adb shell input keyevent KEYCODE_HOME
adb shell "CLASSPATH=$remote timeout 15 app_process / com.termux.x11.ShellServicesCheck"
