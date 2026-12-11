#!/bin/sh
# xdesx-core's NEED, in the app, against what exists.
#
# The app's xdesx-update names the xdesx-core version it needs (NEED). xdesx-core does not know the app's version, so a
# new app may need a new core, never the other way around: NEED <= the published xdesx-core version has to hold at every
# release. It did not once — the app needed 15, the repository had 14, and a phone ran the desktop with an older core
# and no video driver, silently (survey 9.2).
#
#   linux/check/check-need.sh            NEED against this tree's linux/packages/xdesx-core/DEBIAN/control
#   linux/check/check-need.sh --published NEED against the repository the app installs from (network)
#
# Exit 0 PASS, 1 FAIL, 2 could not tell (a NOTE, not a pass). Used by .github/workflows/linux-apt.yml before publishing
# and by linux/check/install-check.sh on a phone.
set -u

root=$(cd "$(dirname "$0")/../.." && pwd)
asset=${XDESX_UPDATE:-$root/lorie-app/src/main/assets/linux/xdesx-update}
control=${XDESX_CORE_CONTROL:-$root/linux/packages/xdesx-core/DEBIAN/control}
repo=${XDESX_APT_URL:-https://n2ray.github.io/xdesx-apt}
suite=resolute

published=0
for arg in "$@"; do
    case $arg in
        --published) published=1 ;;
        *) echo "usage: $0 [--published]" >&2; exit 2 ;;
    esac
done

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; exit 1; }
note() { echo "${yellow}NOTE${plain} $*"; }

[ -r "$asset" ] || { echo "no $asset" >&2; exit 2; }
need=$(sed -n 's/^NEED=\([0-9][0-9]*\).*/\1/p' "$asset" | head -1)
[ -n "$need" ] || { echo "no NEED= in $asset" >&2; exit 2; }
echo "xdesx-core needed by this app: $need"

# $1 <= $2 (both versions as dpkg orders them; plain integers without dpkg)
version_le() {
    case $1$2 in
        *[!0-9]*) if command -v dpkg >/dev/null 2>&1; then dpkg --compare-versions "$1" le "$2"; return; fi
                  [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | head -1)" = "$1" ]; return ;;
        *) [ "$1" -le "$2" ] ;;
    esac
}

tree=
if [ -r "$control" ]; then
    tree=$(sed -n 's/^Version:[[:space:]]*//p' "$control" | head -1)
fi

if [ "$published" -eq 0 ]; then
    [ -n "$tree" ] || { echo "no Version: in $control" >&2; exit 2; }
    echo "xdesx-core in this tree: $tree"
    if version_le "$need" "$tree"; then
        pass "the app's NEED is not ahead of this tree's xdesx-core"
    else
        fail "the app needs xdesx-core $need but this tree only has $tree: bump linux/packages/xdesx-core"
    fi
    exit 0
fi

want="$repo/dists/$suite/main/binary-arm64/Packages"
tmp=$(mktemp "${TMPDIR:-/tmp}/xdesx-need.XXXXXX")
trap 'rm -f "$tmp"' EXIT INT TERM
if ! curl -fsSL --max-time 30 "$want" -o "$tmp" 2>/dev/null; then
    note "could not fetch $want (offline, or the repository is not published yet)"
    [ -n "$tree" ] && echo "     this tree has xdesx-core $tree"
    exit 2
fi
pub=$(awk '/^Package: /{p = ($2 == "xdesx-core")} p && /^Version: /{print $2; exit}' "$tmp")
[ -n "$pub" ] || { note "$want lists no xdesx-core"; exit 2; }
echo "xdesx-core published: $pub"
if version_le "$need" "$pub"; then
    pass "the app's NEED ($need) is not ahead of the published xdesx-core ($pub)"
else
    fail "the app needs xdesx-core $need, the repository has $pub: publish xdesx-core first, or lower NEED"
fi
if [ -n "$tree" ] && [ "$tree" != "$pub" ]; then
    note "this tree has xdesx-core $tree, the repository has $pub: publish from this tree before the app"
fi
exit 0
