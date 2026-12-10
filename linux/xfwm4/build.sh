#!/bin/sh
# Build the Ubuntu package with the window-decoration change, keeping Ubuntu's other patches.
set -eu
srcdir=$(cd "$(dirname "$0")" && pwd)
out=$(realpath -m "$1")
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
# Keep source indices local to this build.
sed 's/^Types: deb$/Types: deb-src/' /etc/apt/sources.list.d/ubuntu.sources > "$work/source.sources"
chmod 755 "$work"
srcapt() { apt-get -o "Dir::Etc::sourcelist=$work/source.sources" -o Dir::Etc::sourceparts=- "$@"; }
srcapt update --list-cleanup=0
# Ubuntu's mirrors 404 a package for a while when it is replaced (libheif, cups on 9 December): refresh and retry
apt_retry() { for _try in 1 2 3; do "$@" && return 0; sleep 5; apt-get update -qq || true; done; return 1; }
apt_retry apt-get install -y --no-install-recommends build-essential dpkg-dev fakeroot
srcapt source xfwm4
cd xfwm4-*/
apt_retry apt-get build-dep -y --no-install-recommends .
patch -p1 < "$srcdir/window-icons.patch"
patch -p1 < "$srcdir/fullscreen-csd.patch"
version=$(dpkg-parsechangelog -S Version)
{
    printf 'xfwm4 (%s+xdesk2) resolute; urgency=medium\n\n' "$version"
    printf '  * Avoid building unused menu icons and reading back their background.\n'
    printf '  * A fullscreen window that draws its own frame keeps the whole screen: its\n'
    printf '    _GTK_FRAME_EXTENTS insets are placed outside the screen instead of inside.\n\n'
    printf ' -- n2ray <n2ray@users.noreply.github.com>  %s\n\n' "$(date -Ru)"
    cat debian/changelog
} > debian/changelog.xdesk
mv debian/changelog.xdesk debian/changelog
DEB_BUILD_OPTIONS="parallel=4 noddebs" dpkg-buildpackage -B -us -uc
cp "../xfwm4_${version}+xdesk2_arm64.deb" "$out/"
