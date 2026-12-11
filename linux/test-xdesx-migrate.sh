#!/bin/sh
# The migration's own test: a copy of a rootfs from before 1.0.0 (xdesk), and what xdesx-core's migrate leaves of it.
# Runs in any Ubuntu container as root, and on the phone under sudo:
#
#     sh linux/test-xdesx-migrate.sh [MIGRATE]      # MIGRATE defaults to the package's usr/lib/xdesx/migrate
#
# It never touches the system it runs on: every rootfs it works on is a directory under $TMPDIR. The four cases are the
# ones a phone can be in: a normal system from before the rename (dry run, real run, and a second run), a /home/xdesk
# that still holds files (reported, never deleted), and a system that is xdesx's already (left alone).
set -u
here=$(cd "$(dirname "$0")" && pwd)
migrate=${1:-$here/packages/xdesx-core/usr/lib/xdesx/migrate}
[ -x "$migrate" ] || [ -r "$migrate" ] || { echo "no migrate script at $migrate" >&2; exit 2; }
[ "$(id -u)" = 0 ] || { echo "run as root (it chowns what it rewrites, as postinst does)" >&2; exit 2; }
BASE=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-migrate-test.XXXXXX") || exit 2
# A temporary directory of its own, never a mount point of anything
trap 'findmnt -R "$BASE" >/dev/null 2>&1 || rm -rf --one-file-system "$BASE"' EXIT INT TERM

fails=0
ok() { echo "ok: $*"; }
no() { echo "FAIL: $*"; fails=$((fails + 1)); }
tree() {  # every file's bytes and every symlink's target: what "changed nothing" is measured on
    find "$1" \( -type f -exec sha256sum {} + -o -type l -printf '%p -> %l\n' \) | sort
}

fixture() {  # $1 = root dir, $2 = the Steam launcher's name, $3 = 1: also leave a file where /home/xdesk was
    r=$1
    mkdir -p "$r/etc/apt/preferences.d" "$r/etc/apt/apt.conf.d" "$r/etc/apt/sources.list.d" "$r/etc/dpkg/dpkg.cfg.d" \
             "$r/etc/profile.d" "$r/etc/chromium.d" "$r/etc/pipewire/pipewire.conf.d" "$r/usr/lib/xdesk" \
             "$r/usr/share/keyrings" "$r/var/lib/xdesk" "$r/home/xdesx/.local/share/applications" "$r/home/xdesx/.local/bin" \
             "$r/home/xdesk"
    printf 'root:x:0:0:root:/root:/bin/bash\ndaemon:x:1:1:daemon:/usr/sbin:/usr/sbin/nologin\nxdesk:x:1000:1000:XDesk:/home/xdesk:/bin/bash\n' >"$r/etc/passwd"
    printf 'root:*:19000:0:99999:7:::\nxdesk:!:19000:0:99999:7:::\n' >"$r/etc/shadow"
    printf 'root:x:0:\ndaemon:x:1:\nxdesk:x:1000:\nsudo:x:27:xdesk\n' >"$r/etc/group"
    printf 'root:*::\nxdesk:!::\n' >"$r/etc/gshadow"
    printf 'xdesk\n' >"$r/etc/hostname"
    printf '127.0.0.1 localhost\n::1 localhost\n# >>> xdesx\n127.0.1.1 xdesk\n# <<< xdesx\n' >"$r/etc/hosts"
    # What the container sees when postinst runs: the app has already bound the home at /home/xdesx, and /home/xdesk is
    # the old binding's place, an empty directory in the rootfs.
    printf '[Desktop Entry]\nExec=/home/xdesk/.local/bin/xdesx-steam\n' >"$r/home/xdesx/.local/share/applications/$2"
    printf '#!/bin/sh\ncd $HOME/.local/share/Steam || exit 1\n' >"$r/home/xdesx/.local/bin/xdesx-steam"
    printf 'the user owns this, not the package\n' >"$r/home/xdesx/notes.txt"
    : >"$r/usr/lib/xdesk/sudo"
    printf '2026-12-09-b84f02a451-xdesk22\n' >"$r/var/lib/xdesk/gpu"
    printf 'APT::Sandbox::User "root";\n' >"$r/etc/apt/apt.conf.d/99xdesk"
    printf 'Package: snapd\n' >"$r/etc/apt/preferences.d/xdesk"
    printf 'export PULSE_SERVER=unix:/tmp/runtime-xdesk/pulse/native\n' >"$r/etc/profile.d/xdesk-pulse.sh"
    printf 'deb https://n2ray.github.io/xdesk-apt resolute main\n' >"$r/etc/apt/sources.list.d/xdesk.sources"
    printf '%s\n' '-----BEGIN PGP PUBLIC KEY BLOCK-----' >"$r/usr/share/keyrings/xdesk-archive.asc"
    printf 'path-exclude=/etc/xdg/autostart/xfce4-power-manager.desktop\n' >"$r/etc/dpkg/dpkg.cfg.d/xdesk"
    printf 'export CHROMIUM_FLAGS="$CHROMIUM_FLAGS --no-sandbox"\n' >"$r/etc/chromium.d/xdesk"
    printf 'context.properties = {}\n' >"$r/etc/pipewire/pipewire.conf.d/xdesk.conf"
    if [ "$3" = 1 ]; then printf 'a file the migration must not delete\n' >"$r/home/xdesk/left.txt"; fi
}

echo "== 1. a system from before 1.0.0: the dry run changes nothing"
R=$BASE/root1
fixture "$R" xdesk-steam.desktop 0
before=$(tree "$R")
out=$(sh "$migrate" --dry-run --root "$R" 2>&1); rc=$?
echo "$out" | sed 's/^/   /'
[ "$rc" = 0 ] && ok "dry run exits 0" || no "dry run exits $rc"
[ "$(tree "$R")" = "$before" ] && ok "dry run changed not one byte" || no "dry run changed the tree"
echo "$out" | grep -q 'would rename xdesk to xdesx in /etc/passwd' && ok "and says what it would rename" || no "no rename in the dry run's words"

echo "== 2. the real run"
out=$(sh "$migrate" --root "$R" 2>&1); rc=$?
echo "$out" | sed 's/^/   /'
[ "$rc" = 0 ] && ok "migration exits 0" || no "migration exits $rc"
grep -qx 'xdesx:x:1000:1000:xdesx:/home/xdesx:/bin/bash' "$R/etc/passwd" && ok "the account is xdesx, uid 1000, home /home/xdesx" || no "passwd: $(grep 1000 "$R/etc/passwd")"
grep -q '^xdesk:' "$R/etc/passwd" "$R/etc/shadow" "$R/etc/group" "$R/etc/gshadow" && no "a name xdesk is left" || ok "no xdesk left in passwd, shadow, group, gshadow"
grep -qx 'xdesx:!:19000:0:99999:7:::' "$R/etc/shadow" && ok "shadow renamed" || no "shadow: $(cat "$R/etc/shadow")"
grep -qx 'xdesx:x:1000:' "$R/etc/group" && ok "group renamed" || no "group: $(cat "$R/etc/group")"
[ "$(stat -c %a:%U "$R/etc/shadow")" = "640:root" ] && ok "shadow keeps shadow-utils' mode" || no "shadow is $(stat -c %a:%U "$R/etc/shadow")"
[ -L "$R/home/xdesk" ] && [ "$(readlink "$R/home/xdesk")" = xdesx ] && ok "/home/xdesk is a symlink to xdesx" || no "/home/xdesk: $(ls -ld "$R/home/xdesk")"
[ -d "$R/home/xdesx" ] && ok "/home/xdesx exists" || no "no /home/xdesx"
[ -f "$R/home/xdesx/notes.txt" ] && [ -f "$R/home/xdesk/notes.txt" ] && ok "the home's files are there, through the new path and the old one" || no "the home's files are gone"
[ "$(head -n 1 "$R/etc/hostname")" = xdesx ] && ok "/etc/hostname says xdesx" || no "hostname: $(cat "$R/etc/hostname")"
grep -qx '127\.0\.1\.1 xdesx' "$R/etc/hosts" && ok "/etc/hosts renamed" || no "hosts: $(cat "$R/etc/hosts")"
[ -f "$R/home/xdesx/.local/share/applications/xdesx-steam.desktop" ] && ok "the Steam launcher is xdesx-steam.desktop" || no "no xdesx-steam.desktop"
[ ! -e "$R/home/xdesx/.local/share/applications/xdesk-steam.desktop" ] && ok "and its old name is gone" || no "xdesk-steam.desktop is still there"
grep -qx 'Exec=/home/xdesx/.local/bin/xdesx-steam' "$R/home/xdesx/.local/share/applications/xdesx-steam.desktop" &&
    ok "its Exec line names the new home" || no "Exec: $(cat "$R/home/xdesx/.local/share/applications/xdesx-steam.desktop")"
left=$(ls "$R/etc/profile.d/xdesk-pulse.sh" "$R/etc/apt/sources.list.d/xdesk.sources" "$R/usr/share/keyrings/xdesk-archive.asc" \
          "$R/etc/chromium.d/xdesk" "$R/etc/apt/preferences.d/xdesk" "$R/etc/apt/apt.conf.d/99xdesk" \
          "$R/etc/dpkg/dpkg.cfg.d/xdesk" "$R/etc/pipewire/pipewire.conf.d/xdesk.conf" 2>/dev/null)
[ -z "$left" ] && ok "nothing of the old name is left in /etc" || no "left behind: $left"
[ -f "$R/var/lib/xdesk/gpu" ] && ok "state that is still named xdesk is left alone (/var/lib/xdesk/gpu)" || no "/var/lib/xdesk/gpu was touched"

echo "== 3. a second run changes nothing"
before=$(tree "$R")
out=$(sh "$migrate" --root "$R" 2>&1); rc=$?
[ "$rc" = 0 ] && [ "$out" = "xdesx-migrate: nothing to do: this system is already xdesx's" ] &&
    ok "the second run says nothing to do" || no "second run: rc=$rc $out"
[ "$(tree "$R")" = "$before" ] && ok "and changed nothing" || no "the second run changed the tree"

echo "== 4. /home/xdesk that still holds files is reported, never deleted"
R2=$BASE/root2
fixture "$R2" xdesk-steam.desktop 1
out=$(sh "$migrate" --root "$R2" 2>&1); rc=$?
echo "$out" | sed 's/^/   /'
[ "$rc" = 1 ] && ok "it fails loudly (exit 1) and postinst installs anyway" || no "exit was $rc, expected 1"
[ -f "$R2/home/xdesk/left.txt" ] && ok "the file in /home/xdesk is untouched" || no "the file in /home/xdesk is gone"
grep -qx 'xdesx:x:1000:1000:xdesx:/home/xdesx:/bin/bash' "$R2/etc/passwd" && ok "the user was renamed all the same" || no "the user was not renamed"

echo "== 5. a system that is xdesx's already"
R3=$BASE/root3
fixture "$R3" xdesx-steam.desktop 0
sed -i 's/^xdesk:/xdesx:/' "$R3/etc/passwd" "$R3/etc/shadow" "$R3/etc/group" "$R3/etc/gshadow"
sed -i 's|:/home/xdesk:|:/home/xdesx:|; s/:XDesk:/:xdesx:/' "$R3/etc/passwd"
sed -i 's/^xdesk$/xdesx/' "$R3/etc/hostname"
sed -i 's/^\(127\.0\.1\.1[[:space:]]\+\)xdesk$/\1xdesx/' "$R3/etc/hosts"
sed -i 's|/home/xdesk|/home/xdesx|g' "$R3/home/xdesx/.local/share/applications/xdesx-steam.desktop"
rmdir "$R3/home/xdesk" && ln -s xdesx "$R3/home/xdesk"
rm -f "$R3/etc/profile.d/xdesk-pulse.sh" "$R3/etc/apt/sources.list.d/xdesk.sources" "$R3/usr/share/keyrings/xdesk-archive.asc" \
      "$R3/etc/chromium.d/xdesk" "$R3/etc/apt/preferences.d/xdesk" "$R3/etc/apt/apt.conf.d/99xdesk" \
      "$R3/etc/dpkg/dpkg.cfg.d/xdesk" "$R3/etc/pipewire/pipewire.conf.d/xdesk.conf"
before=$(tree "$R3")
out=$(sh "$migrate" --root "$R3" 2>&1); rc=$?
[ "$rc" = 0 ] && [ "$out" = "xdesx-migrate: nothing to do: this system is already xdesx's" ] &&
    ok "a fresh install is left alone" || no "fresh install: rc=$rc $out"
[ "$(tree "$R3")" = "$before" ] && ok "and not one byte changed" || no "the fresh install changed"

echo
if [ "$fails" = 0 ]; then echo "PASS the migration: all cases held"; exit 0; fi
echo "$fails FAIL"; exit 1
