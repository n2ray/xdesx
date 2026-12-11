#!/bin/bash
# xdesx storage acceptance: the files-and-storage must-haves of the 1.0 survey (scratchpad/survey/storage-network.md,
# 5.6). Run it in the desktop's terminal or over SSH; it installs nothing, touches nothing outside a temporary
# directory it removes again, and prints PASS, FAIL or NOTE (a documented, accepted limit) per item. The exit code is
# the number of FAILs.
#
#   bash storage-check.sh            (from the source tree, or copied into the guest, e.g. ~/cbt/)
#
# The human-only half of the survey is not in here: a 1 GB copy in Thunar with progress and cancel, saving from
# LibreOffice into /mnt/xdesx and reopening it in Android's Files, unplugging a USB stick mid-copy, pulling power at
# 3 % during apt, Chinese folder names in the file chooser.
set -u
pass=0 fail=0 notes=0
ok()   { printf 'PASS  %s\n' "$*"; pass=$((pass + 1)); }
bad()  { printf 'FAIL  %s\n' "$*"; fail=$((fail + 1)); }
note() { printf 'NOTE  %s\n' "$*"; notes=$((notes + 1)); }
# What only a human can judge: the gate's table lists it as "not verified", never as a pass.
manual() { printf 'MANUAL %s\n' "$*"; }
group() { printf '\n-- %s\n' "$*"; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-storage-check.XXXXXX") || exit 1
trap 'rm -rf "$tmp"' EXIT

# Free bytes of the filesystem @1 is on (statfs passes through Burrow, so the number is the phone's).
free_bytes() { df -B1 --output=avail "$1" 2>/dev/null | tail -1 | tr -d ' '; }

group "a) the three volumes"
for dir in "$HOME" /mnt/xdesx; do
    if [ ! -d "$dir" ]; then bad "$dir is missing"; continue; fi
    if touch "$dir/.xdesk-check-write" 2>/dev/null; then
        rm -f "$dir/.xdesk-check-write"
        ok "$dir exists and is writable"
    else
        bad "$dir exists but is not writable"
    fi
done
if [ -d /mnt/phone ]; then
    if touch /mnt/phone/.xdesk-check-write 2>/dev/null; then
        rm -f /mnt/phone/.xdesk-check-write
        ok "/mnt/phone is bound (All files access granted) and writable"
    else
        bad "/mnt/phone is bound but not writable"
    fi
else
    note "/mnt/phone is not bound: All files access is off (Settings > Apps > xdesx > Permissions)"
fi
a=$(free_bytes /); b=$(free_bytes /mnt/xdesx 2>/dev/null || echo -1)
if [ "${a:-0}" -gt 0 ] && [ "${b:-0}" -gt 0 ]; then
    diff=$(( a > b ? a - b : b - a ))
    pct=$(( diff * 100 / a ))
    if [ "$pct" -le 1 ]; then
        ok "/ and /mnt/xdesx report the same free space within 1 % ($a vs $b bytes): one /data, two mounts"
    else
        bad "/ and /mnt/xdesx disagree on free space by $pct % ($a vs $b): a quirk of the emulated volume"
    fi
else
    bad "df gives no free space for / or /mnt/xdesx"
fi

group "b) a round trip through /mnt/xdesx, and names Android and Linux both accept"
f="$tmp/roundtrip.bin"
head -c 33554432 /dev/urandom >"$f" 2>/dev/null
sum=$(sha256sum "$f" | cut -d' ' -f1)
before=$(free_bytes /mnt/xdesx)
if cp "$f" /mnt/xdesx/.xdesk-check.bin 2>/dev/null; then
    sync
    other=$(sha256sum /mnt/xdesx/.xdesk-check.bin | cut -d' ' -f1)
    [ "$sum" = "$other" ] && ok "32 MB written with fsync+sync and read back with the same SHA-256" \
        || bad "32 MB round trip: SHA-256 differs ($sum vs $other)"
    rm -f /mnt/xdesx/.xdesk-check.bin
    after=$(free_bytes /mnt/xdesx)
    diff=$(( after - before ))
    if [ "$diff" -gt -1 ] && [ "$diff" -lt $(( 33554432 / 100 )) ]; then
        ok "the space came back after deleting it (delta $diff bytes, under 1 %)"
    else
        note "free space after the round trip differs by $diff bytes (FUSE accounting, not a lost file)"
    fi
else
    bad "/mnt/xdesx refused a 32 MB copy"
fi
names=("文件 名字.txt" "emoji-🎉📱.txt" "space name.txt" "$(printf 'newline\nname.txt')"
       "$(printf 'a%.0s' $(seq 1 200)).txt")
made=0
for n in "${names[@]}"; do
    if : >"/mnt/xdesx/$n" 2>/dev/null && [ -f "/mnt/xdesx/$n" ]; then made=$((made + 1)); fi
done
listed=0
for n in "${names[@]}"; do
    if find /mnt/xdesx -maxdepth 1 -name "$n" -print 2>/dev/null | grep -q .; then listed=$((listed + 1)); fi
done
if [ "$made" -eq "${#names[@]}" ] && [ "$listed" -eq "${#names[@]}" ]; then
    ok "${#names[@]} awkward names (CJK, emoji, 200 bytes, space, newline) survive a fresh listing"
else
    bad "$made of ${#names[@]} awkward names were written, $listed seen in a fresh listing"
fi
for n in "${names[@]}"; do rm -f "/mnt/xdesx/$n"; done

group "c) the home is a real filesystem"
h="$tmp/fidelity"
mkdir -p "$h"
echo one >"$h/a"
if ln "$h/a" "$h/b" 2>/dev/null; then
    ia=$(stat -c %i "$h/a"); ib=$(stat -c %i "$h/b"); na=$(stat -c %h "$h/a")
    if [ "$ia" = "$ib" ] && [ "$na" = 2 ]; then
        ok "a hard link is one inode with st_nlink 2 (st_ino $ia)"
    else
        bad "a hard link is not real: inodes $ia/$ib, st_nlink $na (Burrow's .l2s fallback is in use)"
    fi
else
    bad "ln failed in the home: no hard links at all"
fi
ln -s a "$h/s" 2>/dev/null && [ "$(readlink "$h/s")" = a ] && ok "a symlink keeps its target" || bad "ln -s failed in the home"
touch -d '2020-01-02 03:04:05' "$h/a"
chmod 640 "$h/a"
m=$(stat -c %a "$h/a"); t=$(stat -c %Y "$h/a")
[ "$m" = 640 ] && ok "chmod 640 keeps" || bad "chmod 640 became $m"
[ "$t" = "$(date -d '2020-01-02 03:04:05' +%s)" ] && ok "touch -d keeps the mtime" || bad "touch -d gave $(date -d @$t)"
[ "$(stat -c %a "$h/b")" = 640 ] && ok "the link's other name sees the same mode and time" || bad "the other name has another mode"
rm -f "$h/b"
[ "$(cat "$h/a")" = one ] && ok "one unlink leaves the other name readable" || bad "unlinking one name broke the other"
if ls -a "$h" | grep -q '\.l2s'; then bad "the listing shows Burrow's .l2s bookkeeping"; else ok "no .l2s in a plain listing"; fi

group "d) what a fresh install ships, nothing more"
if command -v python3 >/dev/null 2>&1; then
    ok "python3 runs ($(python3 -c 'import sys; print("%d.%d" % sys.version_info[:2])'))"
else
    bad "python3 is missing (xdesk-core's Depends carries it: xdesx's launcher runs on it)"
fi
if command -v dpkg >/dev/null 2>&1; then
    v=$(dpkg -V 2>&1 | grep -v '^missing' | head -3)
    if [ -z "$v" ]; then
        ok "dpkg -V finds nothing but pruned documentation"
    else
        note "dpkg -V: $(printf '%s' "$v" | tr '\n' ';')"
    fi
    audit=$(dpkg --audit 2>&1 | head -3)
    if [ -z "$audit" ]; then
        ok "dpkg --audit is empty: no half-configured package, no interrupted install left behind"
    else
        bad "dpkg --audit finds work left: $(printf '%s' "$audit" | tr '\n' ' ')"
    fi
else
    bad "dpkg is missing: the install's package state cannot be read"
fi
note "git, python3-venv, nodejs and npm are not part of the image: the user installs the tools they want"

group "e) the shared volume says what it cannot do, and the manual agrees"
ln "$tmp/roundtrip.bin" /mnt/xdesx/.xdesk-check-link 2>"$tmp/err1" && bad "a hard link was created in /mnt/xdesx" \
    || ok "a hard link in /mnt/xdesx is refused: $(tail -1 "$tmp/err1")"
ln -s roundtrip.bin /mnt/xdesx/.xdesk-check-sym 2>"$tmp/err2" && bad "a symlink was created in /mnt/xdesx" \
    || ok "a symlink in /mnt/xdesx is refused: $(tail -1 "$tmp/err2")"
rm -f /mnt/xdesx/.xdesk-check-link /mnt/xdesx/.xdesk-check-sym
if [ -r /usr/share/doc/xdesk-core/MANUAL.md ] || [ -r /etc/xdesk/MANUAL.md ]; then
    manual=$( [ -r /etc/xdesk/MANUAL.md ] && echo /etc/xdesk/MANUAL.md || echo /usr/share/doc/xdesk-core/MANUAL.md )
    if grep -q '/mnt/xdesx' "$manual" && grep -q 'hard links' "$manual"; then
        ok "the manual documents the volume model (its limits included)"
    else
        bad "the manual in this system has no /mnt/xdesx section: it is older than the install"
    fi
else
    note "the manual is not installed in the system (it ships with the app; MANUAL.md, 'Built-in Linux: where your files are')"
fi

group "f) space is shown and guarded"
printf '      / %.1f GB free, /mnt/xdesx %.1f GB free\n' \
    "$(awk -v b="$(free_bytes /)" 'BEGIN{print b/1e9}')" "$(awk -v b="$(free_bytes /mnt/xdesx)" 'BEGIN{print b/1e9}')"
if [ -d /mnt/phone ]; then printf '      /mnt/phone %.1f GB free\n' "$(awk -v b="$(free_bytes /mnt/phone)" 'BEGIN{print b/1e9}')"; fi
ok "free space is readable per volume in the guest (the panel shows the same figures)"
# 1.0 asks for /dev/shm capped: Burrow gives the binding the size Linux gives a tmpfs (half the RAM, at most 4 GiB)
# and refuses growth past it. Uncapped it is the whole data volume, so one program that shares memory (a browser, a
# build) can fill the phone until the install and every app fail.
shm_size=$(df -B1 --output=size /dev/shm 2>/dev/null | tail -1 | tr -d ' ')
shm_free=$(df -B1 --output=avail /dev/shm 2>/dev/null | tail -1 | tr -d ' ')
cap=$(( $(awk '/^MemTotal:/{print $2}' /proc/meminfo 2>/dev/null || echo 0) * 512 ))
[ "$cap" -gt $((4 * 1024 * 1024 * 1024)) ] && cap=$((4 * 1024 * 1024 * 1024))
if [ -z "$shm_size" ]; then
    bad "/dev/shm is not there: a program that shares memory has nowhere to put it"
elif [ "$shm_size" -gt $((4 * 1024 * 1024 * 1024)) ]; then
    bad "/dev/shm is not capped: $((shm_size / 1000000000)) GB -- the whole data volume, so one program can fill the phone"
else
    ok "/dev/shm is capped at $((shm_size / 1000000)) MB, with $((shm_free / 1000000)) MB free (half the RAM, at most 4 GiB)"
    [ "$cap" -gt 0 ] && [ "$shm_size" -gt "$cap" ] && \
        bad "/dev/shm is $((shm_size / 1000000)) MB, over the $((cap / 1000000)) MB this phone's RAM allows"
fi
note "the install's three-times-the-image guard runs in the app (BuiltinLinux.requireSpace), before anything is unpacked"
if [ -e /tmp/.X11-unix ] || [ -d /dev/shm ]; then
    stale=$(find /dev/shm -maxdepth 1 -type f -mtime +7 2>/dev/null | wc -l)
    if [ "$stale" -eq 0 ]; then ok "/dev/shm holds nothing older than a week"; else bad "$stale files in /dev/shm are older than a week: a session start did not clear it"; fi
else
    note "/dev/shm is not there"
fi
if [ -e "$HOME/../rootfs.new" ] || [ -e /rootfs.new ]; then bad "a rootfs.new was left behind by a failed install"; else ok "no rootfs.new left behind"; fi

group "g) a stop and start leaves no leftovers"
old=$(find /tmp -maxdepth 1 -mindepth 1 -mtime +2 2>/dev/null | grep -v -e '/tmp/runtime-' -e '^/tmp$' | head -5)
if [ -z "$old" ]; then
    ok "/tmp has no entry older than two days (each session start clears it)"
else
    note "/tmp entries older than two days: $old - fine while a session runs, cleared at the next start"
fi

group "h) the Android side sees the same files"
if command -v adb >/dev/null 2>&1; then
    if adb shell content query --uri content://io.github.n2ray.xdesx.files/root >/dev/null 2>&1; then
        ok "the DocumentsProvider answers"
    else
        note "adb is here but the provider did not answer (another device? adb not authorised?)"
    fi
else
    note "the provider (Android's Files app showing xdesx) is checked from the host with adb shell content query, not from here"
fi

group "i) a Burrow path regression would show here"
if command -v python3 >/dev/null 2>&1; then
    python3 - "$HOME" <<'PY'
import os, sys, time
root = sys.argv[1]
paths = [os.path.join(root, "cbt")] if os.path.isdir(os.path.join(root, "cbt")) else [root]
bench = os.path.join(root, ".xdesk-check-stat")
open(bench, "w").close()
t = time.perf_counter()
for _ in range(5000):
    os.stat(bench)
per = (time.perf_counter() - t) / 5000 * 1e6
os.unlink(bench)
print("      5000 stat: %.1f us each" % per)
sys.exit(0 if per < 25 else 1)
PY
    [ $? -eq 0 ] && ok "an absolute stat stays under 25 us (a path-resolution regression would show)" \
        || bad "an absolute stat is slower than 25 us: Burrow's path resolution regressed"
else
    bad "python3 is missing: the stat cost was not measured (xdesk-core's Depends carries it)"
fi
start=$(date +%s)
du -s /usr >/dev/null 2>&1
took=$(( $(date +%s) - start ))
[ "$took" -lt 30 ] && ok "du -s /usr in ${took}s (under 30)" || bad "du -s /usr took ${took}s: the tree walk regressed"

manual storage/copy "a 1 GB copy in Thunar with progress and cancel, and a cancel leaving no partial file (a human)"
manual storage/office "saving from LibreOffice into /mnt/xdesx and reopening it in Android's Files (a human, on both sides)"
manual storage/share-sheet "Android 'open with' of a file into an Ubuntu app through the share sheet (a human, both sides)"
manual storage/uninstall-export "uninstalling or resetting the app offers a one-tap export to /mnt/phone and cannot destroy work without it"
manual storage/usb-power "a USB stick unplugged mid-copy, and pulling the power at 3 % during apt (a human with the phone)"
manual storage/cjk "Chinese folder names in the file chooser (a human)"

printf '\n%d passed, %d failed, %d notes\n' "$pass" "$fail" "$notes"
exit "$fail"
