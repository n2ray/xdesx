#!/bin/sh
# The same close inside Steam's container, with ours installed in this system by xdesk-session's own lines. Games run
# in there, and the container takes libX11 from the host: 1.1.1-beta.3 left every Proton game without a window.
# For a disposable arm64 Ubuntu (it writes to /usr/local and /etc with sudo). Needs test.sh's packages, python3, xz and
# Mesa's GLX driver, which is what makes the container take the host's libX11.
set -eu
id=4.0.20261110.268882
sha=f917d8660eec07f2ce436df68f34cfb054bb4fd90bffd19f675d1e4a0412fe34
cd "$(dirname "$0")"
w=$(mktemp -d "$HOME/x11-container.XXXXXX"); x=
trap '[ -z "$x" ] || kill "$x" 2>/dev/null || :; sudo rm -rf /usr/local/lib/xdesx/x11 /etc/ld.so.conf.d/00-xdesx-x11.conf /usr/local/bin/xdesx-libx11.so; sudo ldconfig; chmod -R u+w "$w"; rm -rf "$w"' EXIT
curl -fsSL --retry 3 -o "$w/runtime.tar.xz" "https://repo.steampowered.com/steamrt4/images/$id/SteamLinuxRuntime_4-arm64.tar.xz"
echo "$sha  $w/runtime.tar.xz" | sha256sum -c -
tar xf "$w/runtime.tar.xz" -C "$w"
sh build.sh "$w/xdesx-libx11.so"
sudo install -m 755 "$w/xdesx-libx11.so" /usr/local/bin/xdesx-libx11.so
sed -n '/^# BEGIN libX11$/,/^# END libX11$/p' ../../lorie-app/src/main/assets/linux/xdesk-session >"$w/install"
[ -s "$w/install" ]
sudo sh -eu "$w/install"
cc -std=gnu11 -O2 -o "$w/close-test" close-test.c -lXi -lXtst -lXext -lX11
cat >"$w/who.py" <<'PY'
import ctypes
class Info(ctypes.Structure):
    _fields_ = [("file", ctypes.c_char_p), ("base", ctypes.c_void_p), ("name", ctypes.c_char_p), ("addr", ctypes.c_void_p)]
def where(symbol):
    i = Info()
    assert ctypes.CDLL(None).dladdr(ctypes.cast(getattr(x11, symbol), ctypes.c_void_p), ctypes.byref(i))
    return i.file.decode()
x11 = ctypes.CDLL("libX11.so.6")
ctypes.CDLL("libGLX_mesa.so.0")
print("XCloseDisplay:", where("XCloseDisplay"), " XOpenDisplay:", where("XOpenDisplay"))
assert where("XCloseDisplay") != where("XOpenDisplay"), "only one libX11"
PY
Xvfb -displayfd 3 -screen 0 640x480x24 3>"$w/display" 2>"$w/xvfb.log" & x=$!
i=0; until [ -s "$w/display" ]; do i=$((i+1)); [ $i -lt 100 ] || { cat "$w/xvfb.log"; exit 1; }; sleep 0.1; done
export DISPLAY=":$(cat "$w/display")"
t() {  # what it shows, command
    what=$1; shift
    if "$@" >"$w/out" 2>&1; then echo "ok: $what"; grep '^XClose' "$w/out" || :
    else echo "FAIL: $what (status $?)" >&2; tail -40 "$w/out" >&2; exit 1; fi
}
container() { timeout 120 "$w/SteamLinuxRuntime_4-arm64/_v2-entry-point" --verb=run -- "$@"; }
t "here: ours in front of the distribution's" python3 "$w/who.py"
t "here, mouse moving: closes" timeout 5 "$w/close-test" moving
t "in the container: ours in front of the distribution's" container python3 "$w/who.py"
t "in the container, mouse still: closes" container timeout 5 "$w/close-test" still
t "in the container, mouse moving: closes" container timeout 5 "$w/close-test" moving
