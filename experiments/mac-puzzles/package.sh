#!/bin/bash
set -eu
root=$(cd "$(dirname "$0")" && pwd)
out=${1:?output directory}
app=${2:?path to original Puzzles.app}
: "${ANDROID_HOME:?Set ANDROID_HOME}" "${JAVA_HOME:?Set JAVA_HOME}"
tools="$ANDROID_HOME/build-tools/35.0.0"
platform="$ANDROID_HOME/platforms/android-35/android.jar"
mac="$app/Contents/MacOS/Puzzles"
test "$(shasum -a 256 "$mac" | cut -d' ' -f1)" = 761fd5d6a550c256912bd935a6922df3577fe3b740c333a7b62156f6df60901c
mkdir -p "$out"
out=$(cd "$out" && pwd)
"$root/build-native.sh" "$out"
mkdir -p "$out"/{classes,dex,lib/arm64-v8a,assets}
cp -R "$app" "$out/assets/"
mkdir -p "$out/assets/licenses/mac-puzzles"
cp "$CYPORT/LICENSE" "$out/assets/licenses/mac-puzzles/CyPort.txt"
"$JAVA_HOME/bin/javac" --release 8 -classpath "$platform" -d "$out/classes" "$root/java/com/termux/x11/puzzles/PuzzlesActivity.java"
"$JAVA_HOME/bin/jar" cf "$out/activity.jar" -C "$out/classes" .
"$tools/d8" --min-api 34 --lib "$platform" --output "$out/dex" "$out/activity.jar"
"$tools/aapt2" link -I "$platform" --manifest "$root/AndroidManifest.xml" -A "$out/assets" -o "$out/package.apk"
stripbin=$(find "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt" -name llvm-strip | head -1)
"$stripbin" --strip-unneeded "$out/libpuzzles_host.so" -o "$out/lib/arm64-v8a/libpuzzles_host.so"
(cd "$out" && zip -q package.apk lib/arm64-v8a/libpuzzles_host.so)
(cd "$out/dex" && zip -q "$out/package.apk" classes.dex)
"$tools/zipalign" -f -p 4 "$out/package.apk" "$out/aligned.apk"
: "${DEBUG_KEYSTORE:=$HOME/.android/debug.keystore}"
"$tools/apksigner" sign --ks "$DEBUG_KEYSTORE" --ks-key-alias androiddebugkey --ks-pass pass:android --out "$out/mac-puzzles.apk" "$out/aligned.apk"
