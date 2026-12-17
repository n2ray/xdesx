#!/bin/bash
# Linux host with GTK 3, X11 development headers, Xvfb, xauth and dbus-run-session.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src="$here"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
export HOME=$PWD/home
export XDG_RUNTIME_DIR=$PWD/run
export XDG_CONFIG_HOME=$HOME/config
export XDG_CACHE_HOME=$HOME/cache
export GSETTINGS_BACKEND=memory
export GDK_BACKEND=x11
export NO_AT_BRIDGE=1
mkdir -p -m 700 "$HOME" "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME"
cc -std=c11 -Wall -Wextra -Werror -O2 "$here/test-gtk.c" -o gtk-occlusion $(pkg-config --cflags --libs gtk+-3.0 xcomposite x11)
cc -std=c11 -Wall -Wextra -Werror -O2 "$src/main.c" "$src/layers.c" -o xdesx-wm $(pkg-config --cflags --libs x11 xcursor xcomposite xdamage xfixes xrender xext)
timeout 15s xvfb-run -a -s '-screen 0 1280x720x24 -nolisten tcp -noreset' dbus-run-session -- bash -c '
 set -eu
 ./xdesx-wm --layers >wm.log 2>&1 &
 pid=$!
 cleanup() { kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; cat wm.log >&2; }
 trap cleanup EXIT
 ./gtk-occlusion
 kill -0 "$pid"
'
