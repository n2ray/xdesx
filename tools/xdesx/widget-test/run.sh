#!/usr/bin/env bash
# Run only against a disposable Android 15 emulator. No xdesx install or production key.
set -euo pipefail
serial=${1:?Pass emulator-NNNN}
[[ "$serial" =~ ^emulator-[0-9]+$ ]] || exit 2
device(){ adb -s "$serial" "$@"; }
[[ "$(device shell getprop ro.kernel.qemu | tr -d '\r')" = 1 ]]
[[ "$(device shell getprop ro.build.version.sdk | tr -d '\r')" = 35 ]]
pkg=com.termux.x11.widgetqa
if device shell pm path "$pkg" | grep -q '^package:'; then
    echo "Use a clean emulator" >&2
    exit 2
fi
cd "$(dirname "$0")"
main=../../../lorie-app/src/main
tmp=$(mktemp -d)
installed=0
cleanup(){
    if [[ $installed = 1 ]]; then device uninstall "$pkg" >/dev/null || true; fi
    rm -rf "$tmp"
}
trap cleanup EXIT
export PATH="$ANDROID_HOME/build-tools/35.0.0:$PATH"
jar="$ANDROID_HOME/platforms/android-35/android.jar"
mkdir -p "$tmp"/{out,dex,src,res/values}
cp -R res/. "$tmp/res/"
cp "$main/res/values/strings_widgets.xml" "$tmp/res/values/"
aapt2 compile --dir "$tmp/res" -o "$tmp/res.zip"
aapt2 link -I "$jar" --manifest AndroidManifest.xml --java "$tmp/src" --custom-package com.termux.x11.app -o "$tmp/base.apk" "$tmp/res.zip"
javac --release 11 -cp "$jar" -d "$tmp/out" WidgetQA.java "$main/java/com/termux/x11/DesktopWidgets.java" "$tmp/src/com/termux/x11/app/R.java"
(cd "$tmp/out" && jar cf "$tmp/classes.jar" .)
d8 --min-api 31 --lib "$jar" --output "$tmp/dex" "$tmp/classes.jar"
(cd "$tmp/dex" && zip -q "$tmp/base.apk" classes.dex)
export QA_PASS="$(openssl rand -hex 16)"
keytool -genkeypair -alias qa -keyalg RSA -keystore "$tmp/test.jks" -storepass:env QA_PASS -keypass:env QA_PASS -dname CN=QA -validity 2
apksigner sign --ks "$tmp/test.jks" --ks-pass env:QA_PASS --out "$tmp/test.apk" "$tmp/base.apk"
device install --no-incremental "$tmp/test.apk"
installed=1
device shell appwidget grantbind --package "$pkg"
device shell am start -W -n "$pkg/com.termux.x11.WidgetQA"
pid=$(device shell pidof "$pkg" | tr -d '\r')
for i in {1..65}; do
    device logcat -d --pid="$pid" -s WidgetQA:I AndroidRuntime:E > "$tmp/log"
    if grep -q 'PASS widgets' "$tmp/log"; then cat "$tmp/log"; exit 0; fi
    if grep -q 'FATAL EXCEPTION' "$tmp/log"; then break; fi
    sleep 1
done
cat "$tmp/log"
exit 1
