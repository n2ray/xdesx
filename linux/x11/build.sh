#!/bin/sh
# libX11.so.6 that closes a display without hanging (libx11-close.c): build.sh OUTPUT
# Run on Ubuntu (the app needs the arm64 one); needs gcc and libx11-dev. The app installs the result at the start of a
# session (xdesk-session).
set -eu
src=$(dirname "$0")
real=libX11-distribution.so.6
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
compile() { cc -std=c11 -O2 -Wall -Wextra -Werror -fPIC -shared -Wl,-z,relro,-z,now "$@"; }
# An empty stub is enough to record the name of the distribution's library. $ORIGIN finds it in Steam's container, the
# directory's own name is for pressure-vessel, which does not expand $ORIGIN when it looks for what to take along
printf 'int xdesx_libx11_forward_stub;\n' > "$work/forward.c"
compile -Wl,-soname,"$real" -o "$work/libforward.so" "$work/forward.c"
compile -Wl,-soname,libX11.so.6 "$src/libx11-close.c" -Wl,--no-as-needed "$work/libforward.so" -ldl \
    -Wl,--enable-new-dtags,-rpath,'$ORIGIN:/usr/local/lib/xdesx/x11' -o "$1"
readelf -d "$1" | grep -qF "[$real]"
