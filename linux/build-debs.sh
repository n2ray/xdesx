#!/bin/sh
# Build xdesk-core and the GTK portal backport into OUT: build-debs.sh OUT
# The signed xdesx-apt repository supplies both the application image and existing installations.
# Version xdesk-core in DEBIAN/control and the independent GTK backport in portal/build-portal.sh.
set -eu
unset XDESK_APT_KEY  # only make-repo.sh signs the index
SRC=$(cd "$(dirname "$0")" && pwd)
OUT=$1
# XDesk's repository (linux/make-repo.sh makes it). Its public key, once there is one, is linux/apt/xdesk-archive.asc:
# only then does xdesk-core name the repository (a source without its key would make every apt update fail)
REPO_URL=https://n2ray.github.io/xdesx-apt
SUITE=resolute
# The signing keys' fingerprints, checked before xdesk-core carries them
MOZILLA_KEY=35BAA0B33E9EB396F59CA838C0BA5CE6DC6315A3
GOOGLE_KEY=EB4C1BFD4F042F6DDDCCEC917721F63BD38B4796

# Also used by xdesx-apt's publisher in a minimal Ubuntu build container.
[ "$(dpkg --print-architecture)" = arm64 ] || { echo "build in an arm64 Ubuntu container" >&2; exit 1; }
# Ubuntu's mirrors 404 a package for a while when it is replaced (libheif, cups on 9 December): refresh and retry
apt_retry() { for _try in 1 2 3; do "$@" && return 0; sleep 5; apt-get update -qq || true; done; return 1; }
apt_retry apt-get install -y --no-install-recommends build-essential libdrm-dev debhelper \
    gsettings-desktop-schemas-dev libfontconfig-dev libglib2.0-dev libgtk-3-dev meson xdg-desktop-portal-dev xmlto
mkdir -p "$OUT"
sh "$SRC/portal/build-portal.sh" "$OUT"
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
export GNUPGHOME=$W/gnupg
mkdir -m 700 "$GNUPGHOME"

fetch_key() {  # url fingerprint file
    curl -fsSL --retry 3 "$1" | gpg --dearmor > "$3"
    gpg --show-keys --with-colons "$3" | awk -F: '$1 == "fpr" { print $10 }' | grep -qx "$2" ||
        { echo "key $1: fingerprint is not $2" >&2; exit 1; }
    chmod 644 "$3"
}

for p in "$SRC"/packages/*/; do
    name=$(basename "$p")
    t=$W/$name
    cp -a "$p" "$t"
    if [ "$name" = xdesk-core ]; then
        # Hardware video decoding for every program: the libdrm that knows the phone's GPU node, and the VA-API driver
        # libva finds on its own (linux/hwvideo)
        sh "$SRC/hwvideo/build.sh" "$t"
        mkdir -p "$t/usr/share/xdesk/keyrings"
        fetch_key https://packages.mozilla.org/apt/repo-signing-key.gpg "$MOZILLA_KEY" "$t/usr/share/xdesk/keyrings/packages.mozilla.org.gpg"
        fetch_key https://dl.google.com/linux/linux_signing_key.pub "$GOOGLE_KEY" "$t/usr/share/xdesk/keyrings/google-chrome.gpg"
        if [ -f "$SRC/apt/xdesk-archive.asc" ]; then
            install -D -m 644 "$SRC/apt/xdesk-archive.asc" "$t/usr/share/keyrings/xdesk-archive.asc"
            mkdir -p "$t/etc/apt/sources.list.d"
            printf 'Types: deb\nURIs: %s\nSuites: %s\nComponents: main\nSigned-By: /usr/share/keyrings/xdesk-archive.asc\n' \
                "$REPO_URL" "$SUITE" > "$t/etc/apt/sources.list.d/xdesk.sources"
        fi
    fi
    # Everything under etc/ is a conffile (the user's changes survive an upgrade)
    (cd "$t" && find etc -type f 2>/dev/null | sed 's|^|/|') > "$t/DEBIAN/conffiles" || true
    [ -s "$t/DEBIAN/conffiles" ] || rm -f "$t/DEBIAN/conffiles"
    find "$t" -type d -exec chmod 755 {} +
    v=$(sed -n 's/^Version: //p' "$t/DEBIAN/control")
    arch=$(sed -n 's/^Architecture: //p' "$t/DEBIAN/control")
    dpkg-deb --root-owner-group -Zxz -b "$t" "$OUT/${name}_${v}_${arch}.deb" >/dev/null
    echo "$OUT/${name}_${v}_${arch}.deb"
done
