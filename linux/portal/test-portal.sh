#!/bin/sh
# In linux-apt.yml's disposable build container only. Keep the desktop and
# the per-user bus private to this test, including when a host has its own X.
set -eu
linux=$(cd "$(dirname "$0")/.." && pwd)
if [ "${1:-}" != --session ]; then
    export DEBIAN_FRONTEND=noninteractive
    apt-get install -y --no-install-recommends "$1"/xdg-desktop-portal-gtk_*_arm64.deb \
        dbus-x11 python3-gi xauth x11-utils xvfb libxtst6
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    chown nobody "$work"
    runuser -u nobody -- env HOME="$work" XDG_RUNTIME_DIR="$work" sh "$0" --session
    exit
fi
export XDG_CONFIG_HOME=$HOME/.config
mkdir -p "$XDG_CONFIG_HOME/xdg-desktop-portal"
cp "$linux/packages/xdesk-core/usr/share/xdg-desktop-portal/portals.conf" "$XDG_CONFIG_HOME/xdg-desktop-portal/"
xvfb-run -a dbus-run-session -- sh -ec '
    python3 "$1/check/xportal.py" cancel close
    python3 "$1/check/xportal.py" cancel escape
' sh "$linux"
