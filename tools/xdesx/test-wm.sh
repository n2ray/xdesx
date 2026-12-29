#!/bin/sh
# Host-only. XQuartz supplies Xvfb, xauth and libX11 on macOS.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
server=
cleanup() {
    if [ -n "$server" ]; then
        kill "$server" 2>/dev/null || :
        wait "$server" 2>/dev/null || :
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

cc=${CC:-cc}
"$cc" -std=c11 -Wall -Wextra -Werror wm/test-finger.c -o "$tmp/test-finger"
"$tmp/test-finger"
"$cc" -std=c11 -Wall -Wextra -Werror wm/test-model.c -o "$tmp/test-model"
"$tmp/test-model"
"$cc" -std=gnu11 -Wall -Wextra -Werror -pthread wm/test-surface.c -o "$tmp/test-surface"
"$tmp/test-surface"
"$cc" -std=gnu11 -Wall -Wextra -Werror -pthread wm/test-live-scene.c -o "$tmp/test-live-scene"
"$tmp/test-live-scene"
"$cc" -std=gnu11 -Wall -Wextra -Werror -pthread wm/test-live-pipeline.c -o "$tmp/test-live-pipeline"
"$tmp/test-live-pipeline"
"$cc" -std=gnu11 -Wall -Wextra -Werror -pthread wm/test-direct-window.c -o "$tmp/test-direct-window"
"$tmp/test-direct-window"
if [ -x /opt/X11/bin/Xvfb ]; then
    PATH=$PATH:/opt/X11/bin
    x11="-I/opt/X11/include -L/opt/X11/lib -lX11"
    layers="-lXcomposite -lXdamage -lXfixes -lXrender -lXext"
    xtst=-lXtst
    xres=-lXRes
    fixes=-lXfixes
    cursor=-lXcursor
else
    x11=$(pkg-config --cflags --libs x11)
    layers=$(pkg-config --cflags --libs xcomposite xdamage xfixes xrender xext)
    xtst=$(pkg-config --cflags --libs xtst)
    xres=$(pkg-config --cflags --libs xres)
    fixes=$(pkg-config --cflags --libs xfixes)
    cursor=$(pkg-config --cflags --libs xcursor)
fi
"$cc" -std=c11 -Wall -Wextra -Werror wm/main.c wm/layers.c -o "$tmp/xdesx-wm" $cursor $layers $x11
"$cc" -std=c11 -Wall -Wextra -Werror wm/test-x11.c -o "$tmp/test-x11" $xtst $fixes $x11
"$cc" -std=c11 -Wall -Wextra -Werror wm/test-soak.c -o "$tmp/test-soak" $xres $x11
"$cc" -std=c11 -Wall -Wextra -Werror wm/test-layers.c -o "$tmp/test-layers" $xtst $layers $x11
"$cc" -std=c11 -Wall -Wextra -Werror test-window-resize.c -o "$tmp/test-window-resize" $layers $x11

"$cc" -std=c11 -Wall -Wextra -Werror -DXDESX_HOST_LIVE wm/test-live-stack.c wm/layers.c -o "$tmp/test-live-stack" $layers $x11

# Never use the caller's X server or touch their cookie file. Bootstrap the
# server's cookie before Xvfb picks the free display number for the client.
unset DISPLAY
export XAUTHORITY="$tmp/Xauthority"
touch "$XAUTHORITY"
cookie=$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')
xauth add :0 . "$cookie"
Xvfb -displayfd 3 -screen 0 1280x720x24 -nolisten tcp -noreset -auth "$XAUTHORITY" \
    3>"$tmp/display" >"$tmp/server.log" 2>&1 &
server=$!
n=0
while [ ! -s "$tmp/display" ] || ! read -r number < "$tmp/display"; do
    n=$((n+1))
    if [ "$n" -gt 100 ] || ! kill -0 "$server" 2>/dev/null; then
        tail -n 10 "$tmp/server.log" >&2
        echo "Xvfb did not start" >&2
        exit 1
    fi
    sleep .05
done
case "$number" in ''|*[!0-9]*) exit 1 ;; esac
export DISPLAY=":$number"
xauth add "$DISPLAY" . "$cookie"
export XDESX_WM_TEST_DISPLAY=$DISPLAY
"$tmp/test-x11" "$tmp/xdesx-wm"
"$tmp/test-layers" "$tmp/xdesx-wm"
"$tmp/test-live-stack"
"$tmp/test-window-resize"
"$tmp/test-soak" "$tmp/xdesx-wm"
