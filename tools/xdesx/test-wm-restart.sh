#!/bin/bash
# Hang and kill the real xdesx-wm under the real panel, again and again: the panel starts it anew, every window keeps
# its state, the programs live on, and the restarts end. Needs xvfb-run, dbus-run-session, xprop and python3-gi.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -m 700 bin run config home
export HOME=$PWD/home XDG_RUNTIME_DIR=$PWD/run XDG_CONFIG_HOME=$PWD/home GSETTINGS_BACKEND=memory GDK_BACKEND=x11 NO_AT_BRIDGE=1
cc -std=gnu11 -O1 -DHANG_SECONDS=1 "$root"/tools/xdesx/wm/main.c "$root"/tools/xdesx/wm/layers.c -o bin/xdesx-wm \
    $(pkg-config --cflags --libs x11 xcursor xcomposite xdamage xfixes xrender xext)
cc -O1 -w -I"$root"/tools/xdesx/wm "$root"/lorie-app/src/main/assets/xdesx/panel.c -o bin/xdesx-panel \
    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 x11 xi xfixes xcursor) -lm
cat > client.py <<'P'
import gi
gi.require_version("Gtk","3.0")
from gi.repository import Gtk,GLib
a=Gtk.Window(title="client-a");a.set_default_size(300,200);a.show_all()
b=Gtk.Window(title="client-b");b.set_default_size(200,150);b.show_all()
GLib.timeout_add(500,lambda:b.iconify())
m=Gtk.Window(title="client-m");m.maximize();m.show_all()
Gtk.main()
P
# Holds the X server so that the manager waits inside one event: for some seconds, or until the manager is gone.
cat > grab.py <<'P'
import ctypes as C, os, sys, time
x=C.CDLL("libX11.so.6"); x.XOpenDisplay.restype=C.c_void_p; x.XDefaultRootWindow.restype=C.c_ulong
x.XCreateSimpleWindow.restype=C.c_ulong
d=C.c_void_p(x.XOpenDisplay(None))
w=x.XCreateSimpleWindow(d,C.c_ulong(x.XDefaultRootWindow(d)),0,0,50,50,0,C.c_ulong(0),C.c_ulong(0))
x.XGrabServer(d); x.XMapWindow(d,C.c_ulong(w)); x.XSync(d,0)
end=time.monotonic()+float(sys.argv[1])
while time.monotonic()<end and os.path.exists("/proc/%s/fd/0"%sys.argv[2]): time.sleep(.05)
x.XUngrabServer(d); x.XSync(d,0); x.XCloseDisplay(d)
P
cat > inner.sh <<'I'
set -u
manager() { c=$(xprop -root _NET_SUPPORTING_WM_CHECK | sed 's/.*# //'); xprop -id "$c" _NET_WM_NAME 2>/dev/null; }
windows() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //;s/,//g'); do xprop -id "$w" WM_NAME WM_STATE | tr '\n' ' '; echo; done; }
until_true() { for _ in $(seq 100); do "$@" && return 0; sleep .1; done; echo "timed out: $*"; windows; manager; cat panel.log; exit 1; }
managed_by() { manager | grep -qi "\"$1\""; }
wm_pid() { pgrep -P $panel -x xdesx-wm; }
maximized() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //;s/,//g'); do
    xprop -id "$w" WM_NAME _NET_WM_STATE | tr '\n' ' '; echo; done | grep client-m | grep -q MAXIMIZED_VERT; }
kept() { shows client-a Normal && shows client-b Iconic && maximized; }
shows() { windows | grep "$1" | grep -q "state: $2"; }
./bin/xdesx-wm --layers >wm.log 2>&1 & wm=$!
until_true managed_by xdesx-wm
XDESX_WM_MODE=layers ./bin/xdesx-panel >panel.log 2>&1 & panel=$!
until_true shows xdesx-panel Normal
python3 client.py 2>/dev/null & client=$!
until_true shows client-a Normal
until_true shows client-b Iconic
until_true maximized
python3 grab.py 1.4 $wm
until_true kept
kill -0 $wm || { echo "ended by a short stall"; exit 1; }
sleep 2.5
kill -0 $wm || { echo "ended while idle"; exit 1; }
for mode in --layers --layers ""; do
    if [ -z "${hung:-}" ]; then
        hung=1
        python3 grab.py 8 $wm
        grep -q "stuck in one event" wm.log || { echo "a hang went unnoticed"; exit 1; }
    else kill -9 $wm; fi
    for _ in $(seq 50); do wm=$(wm_pid) && break; sleep .1; done
    [ "$(tr '\0' ' ' < /proc/$wm/cmdline)" = "./bin/xdesx-wm ${mode:+$mode }" ] || { echo "wrong mode"; exit 1; }
    until_true managed_by xdesx-wm
    until_true kept
done
kill -9 $wm
sleep 2
! wm_pid || { echo "restarts without end"; exit 1; }
kill -0 $panel && kill -0 $client || { echo "a program ended"; exit 1; }
kill $client $panel
pkill -P $$ || :
echo ok restart
I
timeout 60 xvfb-run -a -s '-screen 0 1280x720x24' dbus-run-session -- bash inner.sh
