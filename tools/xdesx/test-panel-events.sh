#!/bin/sh
# Linux host with GTK 3, libwnck, Xfce development packages and Xvfb.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O2 -Wno-deprecated-declarations -Ixfwm test-panel-events.c -o "$tmp/test-panel-events" \
    $(pkg-config --cflags --libs gtk+-3.0 libxfce4panel-2.0 libwnck-3.0 libxfconf-0 x11 xi xfixes xcursor) -lm
(cd "$tmp" && G_DEBUG=fatal-warnings xvfb-run -a ./test-panel-events)
