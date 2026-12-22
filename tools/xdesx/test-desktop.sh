#!/bin/bash
# Linux desktop regression. The test decoder uses libwebp-dev in place of
# Android's platform image decoder. Set XDESX_TEST_SHOTS to a directory to capture.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
mkdir -p share/xdesx run config home
cp "$root"/tools/xdesx/art/*.png share/xdesx/
cp "$root"/design/1.2.0/assets/wallpapers/fold-*.webp share/xdesx/
export GDK_SCALE=1 GSETTINGS_BACKEND=memory HOME="$tmp/home" XDG_CONFIG_HOME="$tmp/config" GDK_BACKEND=x11 NO_AT_BRIDGE=1 G_DEBUG=fatal-warnings
wm="$root"/tools/xdesx/wm
cc -std=c11 -O2 "$wm/main.c" "$wm/layers.c" -o manager $(pkg-config --cflags --libs x11 xcursor xcomposite xdamage xfixes xrender xext)
cc -O2 -Wno-deprecated-declarations -DXDESX_HOST_WEBP -I"$wm" "$root"/tools/xdesx/test-desktop.c \
    -o desktop $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 x11 xi xfixes xcursor libwebp xtst) -lm
run_desktop() {
xvfb-run -a -s "-screen 0 ${1}x24" dbus-run-session -- bash -ec '
./manager >wm.log 2>&1 & pid=$!
trap "kill $pid 2>/dev/null || true" EXIT
sleep .4
kill -0 "$pid"
./desktop "$@"
' desktop "${@:2}"
}
run_desktop 536x600 --narrow
run_desktop 1440x900
if [ -n "${XDESX_TEST_SHOTS:-}" ]; then cp ./*.png "$XDESX_TEST_SHOTS"/; fi
