#!/bin/sh
# Closes a display while the mouse moves, with the distribution's libX11 and with ours in front of it, installed by
# xdesk-session's own lines. Run on Ubuntu with libx11-dev, libxi-dev, libxtst-dev and Xvfb.
set -eu
cd "$(dirname "$0")"
w=$(mktemp -d); x=
trap '[ -z "$x" ] || kill "$x" 2>/dev/null || :; rm -rf "$w"' EXIT
sh build.sh "$w/xdesx-libx11.so"
cc -std=gnu11 -Wall -Wextra -Werror -O2 -o "$w/close-test" close-test.c -lXi -lXtst -lXext -lX11
Xvfb -displayfd 3 -screen 0 640x480x24 3>"$w/display" 2>"$w/xvfb.log" & x=$!
i=0; until [ -s "$w/display" ]; do i=$((i+1)); [ $i -lt 100 ] || { cat "$w/xvfb.log"; exit 1; }; sleep 0.1; done
export DISPLAY=":$(cat "$w/display")"
t() {  # expected exit status, what it shows, command
    want=$1 what=$2; shift 2; rc=0
    timeout 5 "$@" >"$w/out" 2>&1 || rc=$?
    [ $rc = "$want" ] && { echo "ok: $what"; return; }
    echo "FAIL: $what (status $rc, expected $want)" >&2; cat "$w/out" >&2; exit 1
}
t 0 "distribution, mouse still: closes" "$w/close-test" still
# Once this one closes, libX11 or libXi is fixed and linux/x11 can go
rc=0; timeout 5 "$w/close-test" moving >/dev/null 2>&1 || rc=$?
[ $rc = 124 ] && echo "ok: distribution, mouse moving: hangs" || echo "note: the distribution's libraries no longer hang here (status $rc)"

# xdesk-session's lines, in a copy of the paths they use
mkdir -p "$w/root/etc/ld.so.conf.d" "$w/root/usr/local/bin" "$w/bin"
cp "$w/xdesx-libx11.so" "$w/root/usr/local/bin/"
sed -n '/^# BEGIN libX11$/,/^# END libX11$/p' ../../lorie-app/src/main/assets/linux/xdesk-session | sed "s|/usr/local/|$w/root&|g; s|/etc/|$w/root&|g; s|aarch64-linux-gnu|$(cc -print-multiarch)|" >"$w/install"
[ -s "$w/install" ]
printf '#!/bin/sh\necho run >>"%s/ldconfig.log"\n: >"%s/root/etc/ld.so.cache"\n' "$w" "$w" >"$w/bin/ldconfig"; chmod 755 "$w/bin/ldconfig"
d="$w/root/usr/local/lib/xdesx/x11"
start() { PATH="$w/bin:$PATH" sh -eu "$w/install"; }
runs() { [ "$(wc -l <"$w/ldconfig.log")" -eq "$1" ] && echo "ok: $2" || { echo "FAIL: $2: ldconfig ran $(wc -l <"$w/ldconfig.log") times" >&2; exit 1; }; }
start; cmp "$w/xdesx-libx11.so" "$d/libX11.so.6"; [ "$(cat "$w/root/etc/ld.so.conf.d/00-xdesx-x11.conf")" = "$d" ]; runs 1 "the first start installs it"
# Both can be written within one tick of the file system's clock
touch -r "$d/libX11.so.6" "$w/root/etc/ld.so.cache"; start; runs 1 "the next start changes nothing"
touch -d "1 hour ago" "$w/root/etc/ld.so.cache"; start; runs 2 "an interrupted install is finished"
echo old >"$d/libX11.so.6"; start; cmp "$w/xdesx-libx11.so" "$d/libX11.so.6"; runs 3 "a new version replaces it"
rm "$d/libX11-distribution.so.6"; start; [ -e "$d/libX11-distribution.so.6" ]; runs 4 "a lost link is put back"
rm "$w/root/usr/local/bin/xdesx-libx11.so"; start; runs 4 "a build without it starts too"

export LD_LIBRARY_PATH="$d"
t 0 "ours, mouse still: closes" "$w/close-test" still
for i in 1 2 3 4 5; do t 0 "ours, mouse moving: closes ($i)" "$w/close-test" moving; done
