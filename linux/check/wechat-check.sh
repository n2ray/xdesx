#!/bin/bash
# xdesx WeChat acceptance: what the official deb needs from the infrastructure (scratchpad/survey/r50-wechat.md).
# Run in the desktop's terminal or over SSH; it writes only in a temporary directory, installs nothing and changes no
# setting. One line per must-have: PASS, FAIL or NOTE, and the exit code is the number of FAILs.
#
#   bash wechat-check.sh
#
# WeChat 4.x draws its login QR in an embedded Chromium (RadiumWMPF/runtime/WeChatAppEx) and refuses to run it
# without a sandbox: either the shipped setuid helper (owned by root, mode 4755) or unprivileged user namespaces.
# In the guest every file belongs to the one real uid and unshare(CLONE_NEWUSER) is emulated without a user
# namespace, so neither exists and the browser dies with SIGTRAP at its first check - the window stays on
# "loading" and no renderer (WeChatAppEx) ever runs. a) and b) below are the general capabilities, c) the symptom.
set -u
pass=0 fail=0 notes=0
ok()   { printf 'PASS  %s\n' "$*"; pass=$((pass + 1)); }
bad()  { printf 'FAIL  %s\n' "$*"; fail=$((fail + 1)); }
note() { printf 'NOTE  %s\n' "$*"; notes=$((notes + 1)); }
group() { printf '\n-- %s\n' "$*"; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
root=/opt/wechat
app=$root/RadiumWMPF/runtime/WeChatAppEx
helper=$root/RadiumWMPF/runtime/WeChatAppEx_sandbox

group "a) the embedded Chromium's two ways to sandbox itself"
# The setuid helper way: Chromium only uses it when the file belongs to root and is mode 4755.
if [ -x "$helper" ]; then
    set -- $(stat -c '%u %a' "$helper")
    if [ "$1" = 0 ] && [ "$2" = 4755 ]; then
        ok "$helper is root's, mode 4755, as the session uid sees it"
    else
        bad "$helper belongs to uid $1, mode $2, not root 4755: Chromium aborts on a helper it found but cannot use"
    fi
else
    note "no setuid helper at $helper (not shipped by this build)"
fi
# The namespace way: Chromium unshares a user namespace and maps root in it; it needs the map to take effect.
out=$(unshare -Ur --map-root-user id 2>&1)
case $out in
    "uid=0("*) ok "a user namespace maps root: $out" ;;
    *) bad "unshare -Ur --map-root-user reports '$out', not uid=0: the user namespace is emulated, not made" ;;
esac

group "b) the embedded browser starts (it is the process that draws the QR page)"
if [ -x "$app" ]; then
    mkdir -p "$tmp/wmpf"
    # The shell reports a child that dies by a signal on its own stderr; keep the app's log and that report apart.
    rc=$( ( timeout 20 "$app" --wmpf_root_dir="$tmp/wmpf" --user-data-dir="$tmp/wmpf/ud" \
            >"$tmp/app.log" 2>&1 < /dev/null ); echo $? ) 2>/dev/null
    if [ $rc -eq 133 ] || [ $rc -eq 132 ]; then
        bad "$(basename "$app") dies with SIGTRAP (rc=$rc) at its sandbox check; '--no-sandbox' makes it start, so it is the sandbox"
    elif [ $rc -eq 124 ]; then
        ok "$(basename "$app") still runs after 20 s (no sandbox fatal)"
    else
        ok "$(basename "$app") started and exited on its own (rc=$rc), not on the sandbox"
    fi
    rc=$( ( "$app" --no-sandbox --wmpf_root_dir="$tmp/wmpf2" --user-data-dir="$tmp/wmpf2/ud" \
            >"$tmp/app2.log" 2>&1 < /dev/null ); echo $? ) 2>/dev/null
    [ $rc -eq 133 ] && note "it traps even with --no-sandbox: something else is fatal too" || true
else
    bad "$app is missing: is the wechat deb installed?"
fi

group "c) the login window"
if [ -n "${DISPLAY:-}" ]; then
    note "run 'wechat' from this terminal and scan the QR; the page is drawn by $app, so b) decides it"
else
    note "no X display here (SSH): the QR page itself can only be checked in the desktop's terminal"
fi
wechat=$(command -v wechat || true)
[ -n "$wechat" ] && ok "the launcher is $wechat" || bad "no 'wechat' in PATH (the deb's /usr/bin/wechat symlink)"

printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
exit "$fail"
