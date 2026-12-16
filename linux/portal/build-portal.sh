#!/bin/sh
# Build the native Ubuntu package with the upstream FileChooser fix. The XDesk
# archive and Ubuntu have equal APT priority. +xdesx1 sorts below ubuntu1.1.
set -eu
unset XDESK_APT_KEY
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
base=https://archive.ubuntu.com/ubuntu/pool/main/x/xdg-desktop-portal-gtk
name=xdg-desktop-portal-gtk
version=1.15.3-2ubuntu1+xdesx1

# SHA-256 from the Ubuntu .dsc, including Ubuntu's packaging and patch series.
fetch() {
    if [ -n "${XDESX_PORTAL_SOURCES:-}" ]; then
        cp "$XDESX_PORTAL_SOURCES/${name}_$1" "$work/$1"
    else
        curl -fsSL --retry 3 "$base/${name}_$1" -o "$work/$1"
    fi
    printf '%s  %s\n' "$2" "$work/$1" | sha256sum -c -
}
fetch 1.15.3.orig.tar.xz 47a3743d2419a8601e691db37e85bb5fac5ae4b26842177065cd5f22ada23b37
fetch 1.15.3-2ubuntu1.debian.tar.xz 01b2be7c0b6952db14af13a2ddca9c67812455aa37f4aa0336e4955534266666
cd "$work"
tar -xf 1.15.3.orig.tar.xz
cd "$name-1.15.3"
tar -xf ../1.15.3-2ubuntu1.debian.tar.xz
cp "$here/filechooser-escape.patch" debian/patches/
echo filechooser-escape.patch >> debian/patches/series
cat > ../changelog <<END
$name ($version) resolute; urgency=medium

  * Backport upstream 7fe3fd17 for the GTK file chooser. Escape cancels the request.

 -- n2ray <n2ray@users.noreply.github.com>  Wed, 16 Dec 2026 09:00:00 +0100

END
cat debian/changelog >> ../changelog
mv ../changelog debian/changelog
DEB_BUILD_OPTIONS=noautodbgsym dpkg-buildpackage -us -uc -b
cp "../${name}_${version}_arm64.deb" "$out/"
