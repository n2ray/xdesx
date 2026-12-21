#!/bin/sh
# Linux host with GTK 3, libwnck and Xvfb.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O2 -Wno-deprecated-declarations -Iwm test-panel-events.c -o "$tmp/test-panel-events" \
    $(pkg-config --cflags --libs gtk+-3.0 libwnck-3.0 x11 xi xfixes xcursor) -lm
(cd "$tmp" && GSETTINGS_BACKEND=memory NO_AT_BRIDGE=1 G_DEBUG=fatal-warnings xvfb-run -a ./test-panel-events)
