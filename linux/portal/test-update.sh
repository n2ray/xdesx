#!/bin/sh
# Exercise the APK upgrade path without touching the machine's package database.
set -eu
asset=$(dirname "$0")/../../lorie-app/src/main/assets/linux/xdesk-update
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^ensure_file_chooser() {/,/^}/p' "$asset" | sed "s|/etc/os-release|$work/os-release|g" > "$work/chooser"
. "$work/chooser"
opts=
mark_updating() { :; }
export PATH="$work:$PATH" work
cat > "$work/dpkg-query" <<'STUB'
#!/bin/sh
cat "$work/status"
STUB
cat > "$work/apt-cache" <<'STUB'
#!/bin/sh
echo "  Candidate: $candidate_test"
STUB
cat > "$work/apt-get" <<'STUB'
#!/bin/sh
echo "$*" >> "$work/actions"
exit "${apt_status:-0}"
STUB
chmod +x "$work/apt-get" "$work/apt-cache" "$work/dpkg-query"
old=1.15.3-2ubuntu1
fixed=1.15.3-2ubuntu1+xdesx1
export candidate_test=$fixed
check() {
    printf 'ID=ubuntu\nVERSION_CODENAME=%s\n' "${3:-resolute}" > "$work/os-release"
    echo 'installed install xdg-desktop-portal 1.21.1 arm64' > "$work/status"
    if [ "$2" != missing ]; then
        echo "installed ${4:-install} xdg-desktop-portal-gtk $2 ${5:-arm64}" >> "$work/status"
    fi
    : > "$work/actions"
    ensure_file_chooser
    case "$1" in
        skip) test ! -s "$work/actions" ;;
        upgrade) grep -q 'install .*--only-upgrade --no-remove --no-install-recommends xdg-desktop-portal-gtk$' "$work/actions" ;;
        install) grep -q 'install .*--no-remove --no-install-recommends xdg-desktop-portal xdg-desktop-portal-gtk$' "$work/actions" ;;
    esac
    ! grep -q ' update$' "$work/actions" || exit 1
}
check upgrade "$old"
(export apt_status=100; check upgrade "$old")
check skip "$old" resolute hold
check skip "$old" noble
check skip "$old" resolute install amd64
check skip "$fixed"
check skip "$old.1"
(export candidate_test=$old; check skip "$old")
(export candidate_test=$old.1; check skip "$old")
check install missing
echo "PASS file chooser upgrade policy"
