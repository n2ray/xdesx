#!/bin/bash
# Kill the real xdesx-wm under the real panel: xfwm4 must adopt the windows, minimised ones included, and the
# programs must live on. Needs xfwm4, xvfb-run, dbus-run-session, xprop and python3-gi.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -m 700 bin run config home
export HOME=$PWD/home XDG_RUNTIME_DIR=$PWD/run XDG_CONFIG_HOME=$PWD/home GSETTINGS_BACKEND=memory GDK_BACKEND=x11 NO_AT_BRIDGE=1
cc -std=gnu11 -O1 "$root"/tools/xdesx/wm/main.c "$root"/tools/xdesx/wm/layers.c -o bin/xdesx-wm \
    $(pkg-config --cflags --libs x11 xcursor xcomposite xdamage xfixes xrender xext)
cc -O1 -w -I"$root"/tools/xdesx/xfwm "$root"/lorie-app/src/main/assets/xdesx/panel.c -o bin/xdesx-panel \
    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 libxfconf-0 x11 xi xfixes xcursor) -lm
ln -s "$(command -v xfwm4)" bin/xfwm4
cat > client.py <<'P'
import gi
gi.require_version("Gtk","3.0")
from gi.repository import Gtk,GLib
a=Gtk.Window(title="client-a");a.set_default_size(300,200);a.show_all()
b=Gtk.Window(title="client-b");b.set_default_size(200,150);b.show_all()
GLib.timeout_add(500,lambda:b.iconify())
Gtk.main()
P
cat > inner.sh <<'I'
set -u
manager() { c=$(xprop -root _NET_SUPPORTING_WM_CHECK | sed 's/.*# //'); xprop -id "$c" _NET_WM_NAME 2>/dev/null; }
windows() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //;s/,//g'); do xprop -id "$w" WM_NAME WM_STATE | tr '\n' ' '; echo; done; }
until_true() { for _ in $(seq 100); do "$@" && return 0; sleep .1; done; echo "timed out: $*"; windows; manager; cat panel.log; exit 1; }
managed_by() { manager | grep -qi "\"$1\""; }
shows() { windows | grep "$1" | grep -q "state: $2"; }
./bin/xdesx-wm --layers >wm.log 2>&1 & wm=$!
until_true managed_by xdesx-wm
XDESX_WM_MODE=layers XDESX_WM_AUTO=1 ./bin/xdesx-panel >panel.log 2>&1 & panel=$!
until_true shows xdesx-panel Normal
python3 client.py 2>/dev/null & client=$!
until_true shows client-a Normal
until_true shows client-b Iconic
kill -9 $wm
until_true managed_by xfwm4
until_true shows client-a Normal
until_true shows client-b .
kill -0 $panel && kill -0 $client || { echo "a program ended"; exit 1; }
test -e config/xdesx-wm-compat || { echo "the next start would crash again"; exit 1; }
kill $client $panel
pkill -P $$ || :
echo ok takeover
I
timeout 60 xvfb-run -a -s '-screen 0 1280x720x24' dbus-run-session -- bash inner.sh
