#!/bin/sh
# xdesk-core's NEED, in the app, against what exists.
#
# The app's xdesk-update names the xdesk-core version it needs (NEED). xdesk-core does not know the app's version, so a
# new app may need a new core, never the other way around: NEED <= the published xdesk-core version has to hold at every
# release. It did not once — the app needed 15, the repository had 14, and a phone ran the desktop with an older core
# and no video driver, silently (survey 9.2).
#
#   linux/check/check-need.sh            NEED against this tree's linux/packages/xdesk-core/DEBIAN/control
#   linux/check/check-need.sh --published NEED against the repository the app installs from (network)
#   linux/check/check-need.sh --self-test the version scan itself, on made-up Packages files (no network)
#
# Exit 0 PASS, 1 FAIL, 2 could not tell (a NOTE, not a pass). Used by .github/workflows/linux-apt.yml before publishing
# and by linux/check/install-check.sh on a phone.
set -u

root=$(cd "$(dirname "$0")/../.." && pwd)
asset=${XDESK_UPDATE:-$root/lorie-app/src/main/assets/linux/xdesk-update}
control=${XDESK_CORE_CONTROL:-$root/linux/packages/xdesk-core/DEBIAN/control}
repo=${XDESK_APT_URL:-https://n2ray.github.io/xdesx-apt}
suite=resolute

published=0
selftest=0
for arg in "$@"; do
    case $arg in
        --published) published=1 ;;
        --self-test) selftest=1 ;;
        *) echo "usage: $0 [--published] [--self-test]" >&2; exit 2 ;;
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
echo "xdesk-core needed by this app: $need"

# $1 <= $2 (both versions as dpkg orders them; plain integers without dpkg)
version_le() {
    case $1$2 in
        *[!0-9]*) if command -v dpkg >/dev/null 2>&1; then dpkg --compare-versions "$1" le "$2"; return; fi
                  [ "$(printf '%s\n%s\n' "$1" "$2" | sort -V | head -1)" = "$1" ]; return ;;
        *) [ "$1" -le "$2" ] ;;
    esac
}

# The newest xdesk-core version in a Packages file. The repository keeps several (make-repo.sh copies every package in
# its pool, and apt-ftparchive lists them all), and in no order: the first stanza is not the newest, and "14" is not
# newer than "38".
published_version() {
    top=
    for v in $(awk '/^Package: /{p = ($2 == "xdesk-core")} p && /^Version: /{print $2}' "$1"); do
        if [ -z "$top" ] || version_le "$top" "$v"; then top=$v; fi
    done
    printf '%s' "$top"
}

# What published_version() takes out of a Packages file, in the orders a repository lists versions in. Takes the
# version wanted, then the versions the file is to list.
highest() {
    want=$1
    shift
    : > "$selftest_file"
    for v in "$@"; do printf 'Package: xdesk-core\nVersion: %s\nArchitecture: arm64\n\n' "$v" >> "$selftest_file"; done
    got=$(published_version "$selftest_file")
    if [ "$got" = "$want" ]; then pass "Packages with xdesk-core $*: $got"
    else fail "Packages with xdesk-core $*: took $got, wanted $want"
    fi
}

if [ "$selftest" -eq 1 ]; then
    selftest_file=$(mktemp "${TMPDIR:-/tmp}/xdesk-need.XXXXXX")
    trap 'rm -f "$selftest_file"' EXIT INT TERM
    highest 14 12 13 14
    highest 38 14 38
    highest 38 38 14
    exit 0
fi

tree=
if [ -r "$control" ]; then
    tree=$(sed -n 's/^Version:[[:space:]]*//p' "$control" | head -1)
fi

if [ "$published" -eq 0 ]; then
    [ -n "$tree" ] || { echo "no Version: in $control" >&2; exit 2; }
    echo "xdesk-core in this tree: $tree"
    if version_le "$need" "$tree"; then
        pass "the app's NEED is not ahead of this tree's xdesk-core"
    else
        fail "the app needs xdesk-core $need but this tree only has $tree: bump linux/packages/xdesk-core"
    fi
    exit 0
fi

want="$repo/dists/$suite/main/binary-arm64/Packages"
tmp=$(mktemp "${TMPDIR:-/tmp}/xdesk-need.XXXXXX")
trap 'rm -f "$tmp"' EXIT INT TERM
if ! curl -fsSL --max-time 30 "$want" -o "$tmp" 2>/dev/null; then
    note "could not fetch $want (offline, or the repository is not published yet)"
    [ -n "$tree" ] && echo "     this tree has xdesk-core $tree"
    exit 2
fi
pub=$(published_version "$tmp")
[ -n "$pub" ] || { note "$want lists no xdesk-core"; exit 2; }
echo "xdesk-core published: $pub"
if version_le "$need" "$pub"; then
    pass "the app's NEED ($need) is not ahead of the published xdesk-core ($pub)"
else
    fail "the app needs xdesk-core $need, the repository has $pub: publish xdesk-core first, or lower NEED"
fi
if [ -n "$tree" ] && [ "$tree" != "$pub" ]; then
    note "this tree has xdesk-core $tree, the repository has $pub: publish from this tree before the app"
fi
exit 0
