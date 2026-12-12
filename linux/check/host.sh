#!/bin/bash
# The gate's adb-side items, run from the computer that has the phone on the cable: one run, PASS/FAIL/MANUAL in
# all.sh's format, and the result written where all.sh reads it.
#
#   linux/check/host.sh                     # the reads, and the lifecycle items a-i on the phone
#   linux/check/host.sh --soak 60           # and lifecycle g: an hour in the background
#   linux/check/host.sh --install           # and install-check.sh --fresh (deletes the installed system)
#   linux/check/host.sh --macshare          # and macshare-check.sh (a human drives the Mac meanwhile)
#   XDESK_SERIAL=192.168.1.9:5555 linux/check/host.sh
#   linux/check/host.sh --beta 0.3.8-beta.46   # name the beta the report is for (default: the app's versionName)
#
# What it runs, and what each item is read from:
#   lifecycle a-i  lifecycle-check.sh, on the phone: one foreground service that declares specialUse, the
#                  child-process exemption in force and the battery one read from the app (that one is the owner's to
#                  grant: settings get, device_config get, dumpsys deviceidle whitelist), the screen-off idle (dumpsys
#                  power, Dozing or Asleep), a kill and a relaunch (am kill, am start), a killed X server (logcat), the
#                  clock caps read at a start, the injection service coming back (pidof), and a stop ending every
#                  process of the session but the SSH server its switch keeps (ps, the app's sshpids=). It starts and
#                  kills the app's own processes: that is what items a, c, d, e, h and i are about, and
#                  lifecycle-check.sh says so in its header. No Android setting changes.
#   corners/ends   logcat -d | grep 'panel ends': the app's own two numbers, X px.
#   devices/…      dumpsys notification (the listener the system bound), dumpsys battery (the level the panel shows).
#   input/…        logcat -d: the IME bridge's lines, and no clipboard text in the log.
#   clipboard/…    a text set on the phone with cmd clipboard, then read back in the desktop with xclip over the app's
#                  own ssh (8223): the app announces the copy, the server takes it over, an X client pastes it.
#   macshare/…     macshare-check.sh --macshare: it reads the app's log while a human drives the Mac.
#   install/fresh  install-check.sh --fresh --install: it uninstalls, installs the APK and the system, checks dpkg.
#
# The items it cannot ask are printed as MANUAL with their key (corners/icons, devices/picture, input/text, …): they
# need eyes, hands or a monitor, and all.sh counts them until the owner signs them in gate-signoff (verdicts.sh).
#
# The report goes to ~/.config/xdesk/host-report here and, over ssh, into the guest where all.sh runs (the forward is
# made here: adb forward tcp:18223 tcp:8223; the key is XDESK_SSH_KEY, the login XDESK_SSH_USER and XDESK_SSH for
# another address). all.sh run with the same --beta counts those items as read, and still needs a human for the rest.
#
# Exit: 0 every item this run could ask held; 1 one of them failed; 2 no phone. It leaves the desktop running.
set -u

here=$(cd "$(dirname "$0")" && pwd)
. "$here/verdicts.sh"

serial=${XDESK_SERIAL:-100.87.29.44:5555}
pkg=io.github.n2ray.xdesx
listener=com.termux.x11.NotifyService
soak=0 install=0 macshare=0 apk=${APK:-}
while [ $# -gt 0 ]; do
    case $1 in
        --soak) soak=${2:-60}; shift ;;
        --install) install=1 ;;
        --macshare) macshare=1 ;;
        --beta) gate_beta=${2:-}; shift ;;
        --serial) [ -n "${2:-}" ] || { echo "--serial needs a device" >&2; exit 2; }; serial=$2; shift ;;
        -h|--help) sed -n '2,/^set -u$/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done
# The lifecycle and fresh-install children must operate on the selected device too.
export XDESK_SERIAL="$serial"

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-host.XXXXXX"); trap 'rm -rf "$work"' EXIT
report=$work/report
failures=0; notes=0; recorded=0; held_n=0; left=0

adbx() { adb -s "$serial" "$@"; }
shell() { adb -s "$serial" shell "$@" 2>/dev/null | tr -d '\r'; }

# The desktop, from here: the app's own sshd (8223) through adb. The clipboard section below pastes in the desktop with
# it, and the report at the end lands where all.sh reads it. The key is the panel's own.
guest_user=${XDESK_SSH_USER:-xdesk}
guest_key=${XDESK_SSH_KEY:-$HOME/.ssh/xdesk-guest}
guest_host=${XDESK_SSH:-127.0.0.1:18223}
guest_addr=${guest_host%%:*}; guest_port=${guest_host##*:}
guest() {
    ssh -i "$guest_key" -p "$guest_port" -o BatchMode=yes -o ConnectTimeout=8 \
        -o StrictHostKeyChecking=accept-new "$guest_user@$guest_addr" "$@"
}
adbx forward "tcp:$guest_port" tcp:8223 >/dev/null 2>&1

# Every PASS/FAIL/NOTE names the item's key as its first word - the same key its MANUAL line carries - so all.sh can
# put this run's answer where the human's would be. A NOTE is read but inconclusive: the item stays a human's in
# all.sh, and this run says what it saw.
record() {
    [ -n "$gate_beta" ] || return 0
    printf '%s %s %s %s\n' "$2" "$1" "$(date +%F)" "$gate_beta" >>"$report"
    recorded=$((recorded + 1))
}
pass() { local key=$1; shift; echo "${green}PASS${plain} $key $*"; record PASS "$key"; held_n=$((held_n + 1)); }
fail() { local key=$1; shift; echo "${red}FAIL${plain} $key $*"; record FAIL "$key"; failures=$((failures + 1)); }
note() { local key=$1; shift; echo "${yellow}NOTE${plain} $key $*"; record NOTE "$key"; notes=$((notes + 1)); }
manual() { echo "MANUAL $*"; left=$((left + 1)); }
subject() { printf '\n######## %s\n' "$*"; }

if ! command -v adb >/dev/null 2>&1; then
    echo "no adb here: run this on the computer the phone is plugged into (or one with adb over Wi-Fi)" >&2
    exit 2
fi
if ! adbx get-state >/dev/null 2>&1; then
    echo "no phone at $serial (XDESK_SERIAL names another; adb devices lists them)" >&2
    exit 2
fi

# The beta every line of the report is for, and the one all.sh must be given to count them.
if [ -z "$gate_beta" ]; then
    gate_beta=$(shell dumpsys package "$pkg" | sed -n 's/^ *versionName=//p' | head -1)
fi

echo "XDesk host check — $serial, $(date)"
echo "beta: ${gate_beta:-unknown: dumpsys package gave no versionName, name one with --beta}"
[ "$install" = 1 ] && echo "this run also installs: --install uninstalls the app and the system, as --fresh means"

# ---- lifecycle: the phone's treatment of the session, from a computer -------------------------------------------
# lifecycle-check.sh owns these items and prints PASS/FAIL/NOTE per assertion, lettered a)…i): the letter is the
# item's key suffix. A letter holds when it printed a PASS and no FAIL; a letter the run did not reach stays a
# human's, so all.sh keeps counting it.
subject "lifecycle (lifecycle-check.sh on the phone: it starts, homes, sleeps, kills and stops the app)"
lcout=$work/lifecycle.out
if [ "$soak" -gt 0 ]; then
    bash "$here/lifecycle-check.sh" --soak "$soak" >"$lcout" 2>&1
    lcr=$?
else
    bash "$here/lifecycle-check.sh" >"$lcout" 2>&1
    lcr=$?
fi
cat "$lcout"
held=""; unreached=""
for letter in a b c d e f g h i; do
    if grep -q "^FAIL $letter)" "$lcout"; then
        bad=$(grep -m1 "^FAIL $letter)" "$lcout" | sed "s/^FAIL $letter) //")
        fail "lifecycle/$letter" "$bad"
    elif grep -q "^PASS $letter)" "$lcout"; then
        record PASS "lifecycle/$letter"
        held="$held $letter"
        held_n=$((held_n + 1))
    else
        unreached="$unreached $letter"
    fi
done
[ -n "$held" ] && echo "${green}PASS${plain} lifecycle:${held# } hold on the phone (the evidence is above; the report names each one lifecycle/<letter>)"
if [ -z "$held" ] && [ "$lcr" -ne 0 ]; then
    fail lifecycle "lifecycle-check.sh exited $lcr: $(tail -2 "$lcout" | tr '\n' ' ')"
else
    for letter in $unreached; do
        manual "lifecycle/$letter" "not reached by this run (--soak 60 adds g; the rest of the output says why)"
    done
fi

# ---- corners: the ends the app publishes ------------------------------------------------------------------------
# "panel ends L/R X px" (XdesxPanelState.panelEnds) is logged when they change: 0 for an end with no corner over it
# (an external display, the Mac viewer, the car), a few dozen X px on the phone's own screen. A value near the
# screen's width is a wrong unit or a wrong rotation.
subject "corners (logcat: the app's published panel ends)"
ends=$(adbx logcat -d -s XDesX:I 2>/dev/null | sed -n 's/.*panel ends \([-0-9][0-9]*\)\/\([-0-9][0-9]*\) X px.*/\1 \2/p' | tail -1)
if [ -z "$ends" ]; then
    manual corners/ends "no 'panel ends' line in the log (it is logged when they change: start the desktop, then rerun)"
else
    l=${ends% *}; r=${ends#* }
    if [ "$l" -ge 0 ] && [ "$r" -ge 0 ] && [ "$l" -le 100 ] && [ "$r" -le 100 ]; then
        pass corners/ends "the panel's ends are $l/$r X px: a corner's reach at the icons' top line, nothing near the screen's width"
    else
        fail corners/ends "the panel's ends are $l/$r X px: more than a corner reaches in there (a wrong unit, or the wrong rotation)"
    fi
fi
manual corners/icons "the icons clear the corners: screencap the phone's own screen in both landscape rotations and in portrait (adb exec-out screencap -p) and look at the top-left X and the top-right bell"

# ---- devices: what the system bound and reports -----------------------------------------------------------------
subject "devices (dumpsys: the notification listener, the battery)"
enabled=$(shell settings get secure enabled_notification_listeners)
live=$(shell dumpsys notification | grep -c "$listener")
case $enabled in
    *"$listener"*)
        if [ "${live:-0}" -gt 0 ]; then
            pass devices/f-listener "notification access is granted and the system has it bound ($listener, $live mention(s) in dumpsys notification)"
        else
            note devices/f-listener "granted with notification access, but not bound yet (the system binds it at the next notification or app start)"
        fi ;;
    *)
        note devices/f-listener "notification access is not granted - a setting the owner gives, not a build failure: the app opens Android's list (settings › 通知 › 手机通知访问设置, the system's 通知使用权 / Notification access), where xdesk must be allowed; until then the panel's notification list stays empty (enabled_notification_listeners='${enabled}')" ;;
esac
battery=$(shell dumpsys battery)
level=$(printf '%s\n' "$battery" | sed -n 's/^ *level: //p' | head -1)
state=$(printf '%s\n' "$battery" | sed -n 's/^ *status: //p' | head -1)
powered=$(printf '%s\n' "$battery" | sed -n 's/^ *AC powered: //p' | head -1)
case $level in
    ''|*[!0-9]*)
        note devices/f-battery "dumpsys battery gave no level (${level:-nothing}): nothing for the panel to show" ;;
    *)
        if [ "$level" -ge 1 ] && [ "$level" -le 100 ] && [ -n "$state" ]; then
            pass devices/f-battery "the phone reads level=$level status=$state AC powered=$powered - the panel's text is this broadcast (its look is devices/picture)"
        else
            fail devices/f-battery "an unusable reading: level=${level:-?} status=${state:-?} (the panel would show nothing)"
        fi ;;
esac
manual devices/picture "the camera's picture: colour, upright, not mirrored; the panel's battery and network text; and a notification after a reboot (a human)"
manual devices/windows-two "two Android apps as two windows with their titles (dumpsys display names them), and closing one leaves one (a human)"

# ---- input: the bridge's own lines, and the clipboard that must not be among them -------------------------------
subject "input (logcat: the IME bridge, the clipboard)"
ime=$(adbx logcat -d 2>/dev/null | grep -E 'IME: (dropped|connection|raw keys|text through|kept over a restart)')
if [ -z "$ime" ]; then
    manual input/f-ime "no IME line in the log: type in a desktop text field from the phone, then rerun (a dropped call is a lost character)"
elif printf '%s\n' "$ime" | grep -q 'dropped'; then
    fail input/f-ime "$(printf '%s\n' "$ime" | grep -c 'dropped') IME call(s) dropped on a replaced connection: $(printf '%s\n' "$ime" | grep 'dropped' | tail -1 | sed 's/.*IME: //')"
else
    pass input/f-ime "$(printf '%s\n' "$ime" | grep -c .) IME line(s), none dropped; last: $(printf '%s\n' "$ime" | tail -1 | sed 's/.*IME: //')"
fi
# The gate's own input area copies 64 KiB of text through XDesk: not one byte of it may reach the log.
if ! leak=$(set -o pipefail; adbx logcat -d 2>/dev/null |
        awk '/xdesk 输入 检查|Zeile [0-9]* mit Umlauten/{n++} END{if (!NR) exit 1; print n+0}'); then
    note input/f-clip "no readable logcat evidence for clipboard privacy"
elif [ "$leak" -gt 0 ]; then
    fail input/f-clip "the clipboard's own text is in the log ($leak line(s)): a copy may log that it happened, never the text"
else
    pass input/f-clip "no clipboard text in the log (the gate's 64 KiB copy, by its first line and its filler line)"
fi
manual input/gestures "every gesture in SHORTCUTS.md §5 (pad, keyboard, Ctrl+Alt) emits its documented action (a human, in the live shell)"
manual input/text "text input: 500 characters of CJK + emoji + autocorrect through Gboard and fcitx5-android, no loss, no duplication"
manual input/caret "the caret box and the tap/drag latency, haptics, and two-finger inertia (a human in Chrome, Firefox, LibreOffice)"

# ---- clipboard: a copy made on Android, pasted in the desktop ---------------------------------------------------
# clipboard-check.sh runs inside the desktop and can only copy there (X to X). This direction needs the phone to be the
# copier, so it is asked here: Android's own clipboard is set (adb's shell uid), the app's listener announces it, the
# server takes the copy over, and an X client on the desktop pastes what Android copied - the whole bridge, both
# processes, no human. A copy a person makes (a long one, an image) is still clipboard-check.sh's MANUAL line.
subject "clipboard (the phone copies a text, the desktop pastes it)"
token="xdesk-android-copy-$(date +%s)-Zeile-der-schnelle-braune-Fuchs"
if ! adbx shell cmd clipboard set text "$token" >/dev/null 2>&1; then
    manual clipboard/from-android "this Android answered no to 'cmd clipboard set text' (no such command, or not allowed): copy '$token' by hand in any Android app, then in the desktop: DISPLAY=:19 xclip -sel c -o"
else
    got=
    for i in 1 2 3 4 5 6 7 8 9 10; do
        # Compare inside the guest. The previous clipboard can contain a password.
        got=$(guest "DISPLAY=:19 python3 -c 'import subprocess, sys
data = subprocess.check_output(sys.argv[2:])
print(1 if data == sys.argv[1].encode() else 0 if data else -1)' '$token' timeout 10 xclip -sel c -o" 2>/dev/null) || got=
        [ "$got" = 1 ] && break
        sleep 1
    done
    if [ "$got" = 1 ]; then
        pass clipboard/from-android "a copy made on the phone pasted in the desktop character for character: the app's listener announced it and the X server served it (${#token} characters)"
    elif [ "$got" != 0 ]; then
        note clipboard/from-android "the phone's clipboard was set but the desktop's selection stayed empty (clipboard sync off, the desktop in the background, no X session on :19, or no xclip there): DISPLAY=:19 xclip -sel c -o"
    else
        fail clipboard/from-android "the desktop pasted different bytes from the test copy"
    fi
fi
manual clipboard/from-android-image "an image copied on the phone (a screenshot) pastes in the desktop as image/png: adb can set text, not a picture a person copied (a human, on the desktop: xclip -sel c -o -t image/png > /tmp/c.png)"

# ---- the two scripts that need more than a cable ----------------------------------------------------------------
if [ "$macshare" = 1 ]; then
    subject "macshare (macshare-check.sh: a human drives the Mac, the app's log is read here)"
    mcout=$work/macshare.out
    bash "$here/macshare-check.sh" --device "$serial" >"$mcout" 2>&1
    cat "$mcout"
    if grep -q '^FAIL' "$mcout"; then
        fail macshare/checks "$(grep -m1 '^FAIL' "$mcout")"
    elif [ "$(grep -c '^PASS' "$mcout")" -eq 0 ]; then
        manual macshare/checks "the Mac's session did not happen: open it from the dock on the phone and rerun (nothing was asserted)"
    else
        pass macshare/checks "$(grep -c '^PASS' "$mcout") assertion(s) on the Mac's session held"
    fi
else
    subject "macshare (not run)"
    manual macshare/checks "not run: --macshare, with a Mac sharing its screen to the phone"
fi

if [ "$install" = 1 ]; then
    subject "install (install-check.sh --fresh: it uninstalls, installs the APK and the system)"
    icout=$work/install.out
    APK="$apk" bash "$here/install-check.sh" --fresh >"$icout" 2>&1
    icr=$?
    cat "$icout"
    if [ "$icr" -ne 0 ] || grep -q '^FAIL' "$icout"; then
        fail install/fresh "$(grep -m1 '^FAIL' "$icout" | cut -c1-140) (exit $icr)"
    elif [ "$(grep -c '^PASS' "$icout")" -eq 0 ]; then
        manual install/fresh "nothing was asserted (exit $icr, no APK?): APK=/path/to/xdesx.apk linux/check/host.sh --install"
    else
        pass install/fresh "$(grep -c '^PASS' "$icout") assertion(s) held: installed and running without a tap"
    fi
else
    subject "install (not run)"
    manual install/fresh "not run: --install with the APK in \$APK (it deletes the installed system, so it is not the default)"
fi

# ---- the report, where all.sh reads it --------------------------------------------------------------------------
echo
if [ ! -s "$report" ]; then
    echo "nothing was recorded: no beta is known, so no line would count (name one with --beta)" >&2
else
    mkdir -p "$(dirname "$gate_host")" 2>/dev/null
    if cp "$report" "$gate_host" 2>/dev/null; then
        echo "report: $gate_host"
    else
        echo "report: could not be written to $gate_host" >&2
    fi
    if guest "mkdir -p .config/xdesk && cat > .config/xdesk/host-report" <"$report" 2>/dev/null; then
        echo "        and in the guest: ~/.config/xdesk/host-report (where all.sh reads it)"
    else
        echo "        not copied into the guest: no ssh with $guest_key (XDESK_SSH, XDESK_SSH_USER)" >&2
        echo "        copy it once by hand: adb forward tcp:$guest_port tcp:8223; ssh -i $guest_key -p $guest_port $guest_user@$guest_addr 'cat > .config/xdesk/host-report' < $gate_host" >&2
    fi
fi

echo
if [ -n "$gate_beta" ]; then
    echo "$recorded item(s) for $gate_beta: $held_n hold, $failures failed, $notes inconclusive; $left left to a human."
    echo "all.sh counts them when it runs in the desktop's terminal with: --beta $gate_beta"
    echo "what is left to a human: its MANUAL lines, signed in $gate_signoff (<area> <item-key> <date> <beta>)"
else
    echo "$held_n item(s) held, $failures failed, $notes inconclusive, $left left to a human."
    echo "no beta was known, so nothing was written where all.sh reads it (name one with --beta)" >&2
fi
if [ "$failures" -gt 0 ]; then
    echo "${red}FAIL${plain} — $failures item(s) of the adb side do not hold."
    exit 1
fi
echo "${green}PASS${plain} — every adb-side item this run could ask held."
exit 0
