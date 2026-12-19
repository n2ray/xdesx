#!/bin/sh
# lost-grab.h in Xorg with the dummy driver. Linux only: xserver-xorg-core, -dev, -video-dummy, libx11-dev.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
server=
cleanup() {
    if [ -n "$server" ]; then kill "$server" 2>/dev/null || :; wait "$server" 2>/dev/null || :; fi
    rm -rf "$out"
}
trap cleanup EXIT
modules=$(pkg-config --variable=moduledir xorg-server)
mkdir -p "$out/extensions"
cc -std=gnu11 -Wall -fPIC -shared $(pkg-config --cflags xorg-server) "$here/module.c" \
    -o "$out/extensions/liblostgrab.so"
cc -std=gnu11 -Wall -Wextra -Werror "$here/client.c" -o "$out/client" -lX11
cat >"$out/xorg.conf" <<CONF
Section "Files"
    ModulePath "$out,$modules"
EndSection
Section "Module"
    Load "lostgrab"
EndSection
Section "ServerFlags"
    Option "AutoAddDevices" "false"
EndSection
Section "Device"
    Identifier "dummy"
    Driver "dummy"
EndSection
CONF
# The server writes the display's number once it listens
mkfifo "$out/ready"
"${XORG:-/usr/lib/xorg/Xorg}" -displayfd 3 -config "$out/xorg.conf" -logfile "$out/log" -noreset -nolisten tcp \
    3>"$out/ready" >"$out/err" 2>&1 &
server=$!
number=$(timeout 20 head -n 1 "$out/ready") || :
[ -n "$number" ] && grep -q 'Module lostgrab:' "$out/log" || { tail -n 30 "$out/log" "$out/err"; exit 1; }
DISPLAY=:$number timeout 60 "$out/client" || { tail -n 15 "$out/log"; exit 1; }
