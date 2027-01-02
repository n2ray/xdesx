#!/bin/bash
# Hang and kill the real xdesx-wm under the real panel, again and again: the panel starts it anew, every window keeps
# its state, the programs live on, and retries back off. Then the same to the panel: its keeper starts it anew, and the
# new one brings the manager back. Needs xvfb-run, dbus-run-session, xprop and python3-gi.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -m 700 bin run config home
export HOME=$PWD/home XDG_RUNTIME_DIR=$PWD/run XDG_CONFIG_HOME=$PWD/home GSETTINGS_BACKEND=memory GDK_BACKEND=x11 NO_AT_BRIDGE=1
cc -std=gnu11 -O1 -DHANG_SECONDS=1 "$root"/tools/xdesx/wm/main.c "$root"/tools/xdesx/wm/layers.c -o bin/xdesx-wm \
    $(pkg-config --cflags --libs x11 xcursor xcomposite xdamage xfixes xrender xext)
cc -O1 -w -DHANG_SECONDS=3 -I"$root"/tools/xdesx/wm "$root"/lorie-app/src/main/assets/xdesx/panel.c -o bin/xdesx-panel \
    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 x11 xi xfixes xcursor) -lm
cat > client.py <<'P'
import gi
gi.require_version("Gtk","3.0")
from gi.repository import Gtk,GLib
a=Gtk.Window(title="client-a");a.set_default_size(300,200);a.show_all()
b=Gtk.Window(title="client-b");b.set_default_size(200,150);b.show_all()
GLib.timeout_add(500,lambda:b.iconify())
m=Gtk.Window(title="client-m");m.set_default_size(320,240);m.maximize();m.show_all()
t=Gtk.Window(title="client-t");t.set_default_size(340,260);t.show_all()
Gtk.main()
P
# Holds the X server so that the manager waits inside one event: for some seconds, or until the manager is gone.
cat > grab.py <<'P'
import ctypes as C, os, sys, time
x=C.CDLL("libX11.so.6"); x.XOpenDisplay.restype=C.c_void_p; x.XDefaultRootWindow.restype=C.c_ulong
x.XCreateSimpleWindow.restype=C.c_ulong
d=C.c_void_p(x.XOpenDisplay(None))
w=x.XCreateSimpleWindow(d,C.c_ulong(x.XDefaultRootWindow(d)),0,0,50,50,0,C.c_ulong(0),C.c_ulong(0))
x.XGrabServer(d); x.XMapWindow(d,C.c_ulong(w))
# Nothing is added, but the panel hears of a change and asks what it is.
x.XChangeProperty(d,C.c_ulong(x.XDefaultRootWindow(d)),C.c_ulong(x.XInternAtom(d,b"_NET_CLIENT_LIST",0)),
                  C.c_ulong(33),32,2,b"",0)
x.XSync(d,0)
end=time.monotonic()+float(sys.argv[1])
while time.monotonic()<end and os.path.exists("/proc/%s/fd/0"%sys.argv[2]): time.sleep(.05)
x.XUngrabServer(d); x.XSync(d,0); x.XCloseDisplay(d)
P
cat > ask.py <<'P'
import ctypes as C, sys
class Message(C.Structure):
    _fields_=[("type",C.c_int),("serial",C.c_ulong),("sent",C.c_int),("display",C.c_void_p),("window",C.c_ulong),
              ("name",C.c_ulong),("format",C.c_int),("data",C.c_long*5),("pad",C.c_long*24)]
x=C.CDLL("libX11.so.6"); x.XOpenDisplay.restype=C.c_void_p; x.XDefaultRootWindow.restype=C.c_ulong
x.XInternAtom.restype=C.c_ulong
d=C.c_void_p(x.XOpenDisplay(None))
atom=lambda n: x.XInternAtom(d,n.encode(),0)
data=[int(v) if v.isdigit() else atom(v) for v in sys.argv[3:]]
e=Message(type=33,window=int(sys.argv[1],16),name=atom(sys.argv[2]),format=32,data=(C.c_long*5)(*data))
x.XSendEvent(d,C.c_ulong(x.XDefaultRootWindow(d)),0,C.c_long(1<<20|1<<19),C.byref(e)); x.XSync(d,0)
P
cat > inner.sh <<'I'
set -u
manager() { c=$(xprop -root _NET_SUPPORTING_WM_CHECK | sed 's/.*# //'); xprop -id "$c" _NET_WM_NAME 2>/dev/null; }
windows() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //;s/,//g'); do xprop -id "$w" WM_NAME WM_STATE | tr '\n' ' '; echo; done; }
until_true() { for _ in $(seq 100); do "$@" && return 0; sleep .1; done; echo "timed out: $*"; windows; manager; cat panel.log; exit 1; }
managed_by() { manager | grep -qi "\"$1\""; }
# The panel is the child of its keeper, and a manager started again is the panel's.
panel_pid() { pgrep -P $panel -x xdesx-panel; }
wm_pid() { p=$(panel_pid) && pgrep -P $p -x xdesx-wm; }
window() { for w in $(xprop -root _NET_CLIENT_LIST | sed 's/.*# //;s/,//g'); do
    xprop -id "$w" WM_NAME | grep -q "\"$1\"" && echo "$w" && return 0; done; return 1; }
place() { xwininfo -id "$(window "$1")" | awk '/Absolute|Width|Height/ {printf "%s ",$NF}'; }
placed() { [ "$(place "$1")" = "$2" ]; }
sized() { case "$(place "$1")" in *" $2 ") return 0;; esac; return 1; }
replaced() { p=$(panel_pid) && [ "$p" != "$1" ] && shows xdesx-panel Normal; }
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
until_true shows client-t Normal
sleep .5
free=$(place client-t)
python3 ask.py "$(window client-t)" _XDESX_TILE_WINDOW 1
for _ in $(seq 50); do placed client-t "$free" || break; sleep .1; done
tiled=$(place client-t)
[ "$tiled" != "$free" ] || { echo "not tiled"; exit 1; }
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
    until_true placed client-t "$tiled"
done
python3 ask.py "$(window client-t)" _XDESX_TILE_WINDOW 0
until_true placed client-t "$free"
python3 ask.py "$(window client-m)" _NET_WM_STATE 0 _NET_WM_STATE_MAXIMIZED_VERT _NET_WM_STATE_MAXIMIZED_HORZ
until_true sized client-m "320 240"
# The plain replacement also exits. Keep the desktop alive through a longer
# outage and recover it without restarting the panel or launching apps again.
old=$(panel_pid)
kill -9 $wm
sleep 2
! wm_pid || { echo "restarting too quickly"; exit 1; }
grep -q "killed by signal 9" panel.log || exit 1
grep -q "mode=render" panel.log || exit 1
grep -q "retry in 15000 ms" panel.log || exit 1
sleep 12
until_true managed_by xdesx-wm
[ "$old" = "$(panel_pid)" ] || exit 1
until_true shows client-a Normal
until_true shows client-b Iconic
wm=$(wm_pid)
kill -9 "$wm"
sleep .5
kill -0 $panel && kill -0 $client || { echo "a program ended"; exit 1; }
# A new panel finds no manager and starts one.
old=$(panel_pid)
kill -9 $old
until_true replaced $old
until_true managed_by xdesx-wm
until_true shows client-a Normal
# Two seconds of failed exec used to spend the entire retry budget.
old=$(panel_pid)
mv bin/xdesx-wm bin/paused
kill -9 "$(wm_pid)"
sleep 2
mv bin/paused bin/xdesx-wm
until_true managed_by xdesx-wm
grep -q "spawn failed:" panel.log || exit 1
[ "$old" = "$(panel_pid)" ] || exit 1
until_true shows client-b Iconic
python3 ask.py "$(window client-t)" _XDESX_TILE_WINDOW 1
until_true placed client-t "$tiled"
# Both hang at once, both come back.
old=$(panel_pid)
python3 grab.py 20 $old
grep -q "xdesx-panel: stuck in one event" panel.log || { echo "a hung panel went unnoticed"; ps -o pid,ppid,etimes,stat,wchan:20,args; cat panel.log; exit 1; }
until_true replaced $old
until_true managed_by xdesx-wm
until_true shows client-a Normal
until_true shows client-b Iconic
kill -0 $client || { echo "a program ended"; exit 1; }
# The panel goes with its keeper.
old=$(panel_pid)
kill $panel
for _ in $(seq 30); do kill -0 $old 2>/dev/null || break; sleep .1; done
! kill -0 $old 2>/dev/null || { echo "a panel outlived its keeper"; exit 1; }
grep -E "xdesx-wm: (restart mode|no owner|killed by|owner|lost owner|exit status)" panel.log
kill $client
pkill -P $$ || :
echo ok restart
I
timeout 150 xvfb-run -a -s '-screen 0 1280x720x24' dbus-run-session -- bash inner.sh
