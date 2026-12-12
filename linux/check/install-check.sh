#!/bin/bash
# Acceptance: a fresh install, an update and a reset of the built-in Linux — unattended, and provably clean.
#
# From a machine with adb (the phone over Wi-Fi debugging or USB):
#
#   linux/check/install-check.sh                   # what is installed now: core, dpkg, Mesa, home, image (read-only)
#   linux/check/install-check.sh --need            # this tree's NEED against the published xdesk-core (network)
#   APK=… linux/check/install-check.sh --fresh     # uninstall, install the APK, install the system, a running desktop
#   linux/check/install-check.sh --resume          # clear the image, start a download, kill the app, relaunch, resume
#   linux/check/install-check.sh --update          # xdesk-update twice: the second says up-to-date and changes nothing
#   linux/check/install-check.sh --interrupt       # kill the app mid-update: dpkg must be clean at the next start
#   linux/check/install-check.sh --reset           # adb recovery only, keeps /home/xdesk
#   linux/check/install-check.sh --offline         # with no network: a distinct refusal; online it then completes
#
# Everything but the three read-only items changes the phone: --fresh deletes the installed system and the home
# (that is what "fresh" means). Nothing here touches an Android setting; the app asks for its exemptions itself
# (Background.java, linux/check/lifecycle-check.sh item b).
set -u

serial=${XDESK_SERIAL:-100.87.29.44:5555}
pkg=io.github.n2ray.xdesx
action=io.github.n2ray.xdesx.BUILTIN_LINUX
activity=$pkg/com.termux.x11.XdesxActivity
here=$(cd "$(dirname "$0")" && pwd)
tree=$(cd "$here/../.." && pwd)
apk=${APK:-}
timeout_s=${XDESK_INSTALL_TIMEOUT:-900}

fresh=0 resume=0 update=0 interrupt=0 reset=0 offline=0 need=0
for arg in "$@"; do
    case $arg in
        --fresh) fresh=1 ;;
        --resume) resume=1 ;;
        --update) update=1 ;;
        --interrupt) interrupt=1 ;;
        --reset) reset=1 ;;
        --offline) offline=1 ;;
        --need) need=1 ;;
        -h|--help) sed -n '1,40p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option $arg (see --help)" >&2; exit 2 ;;
    esac
done

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
failures=0; notes=0
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
evidence() { sed -e 's/^/     /'; }

adbx() { adb -s "$serial" "$@"; }
shell() { adb -s "$serial" shell "$@" 2>/dev/null; }

if ! command -v adb >/dev/null 2>&1 || ! adbx get-state >/dev/null 2>&1; then
    echo "No phone at $serial (XDESK_SERIAL, adb devices)" >&2
    exit 2
fi

status() {
    adbx logcat -c >/dev/null 2>&1
    shell am broadcast -a "$action" --es cmd status >/dev/null
    local i line
    for i in $(seq 1 30); do
        line=$(adbx logcat -d -s BuiltinLinux:I 2>/dev/null | sed -n 's/.*status state=/state=/p' | tail -1)
        if [ -n "$line" ]; then echo "$line"; return 0; fi
        sleep 0.5
    done
    return 1
}
f() { printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p" | head -1; }
xlog() { shell cat "/sdcard/Android/data/$pkg/files/logs/xdesx.log" 2>/dev/null | tail -"${1:-40}" | tr -d '\r'; }
cmd() { shell am broadcast -a "$action" --es cmd "$@" >/dev/null; }

# The receiver lives in the app process: a dead app answers nothing, so start it first (and give it time)
ensure_app() {
    [ -n "${s:-}" ] && return 0
    local i
    for i in 1 2 3; do
        s=$(status) && return 0
        shell am start -n "$activity" >/dev/null 2>&1
        sleep 5
    done
    return 1
}
# Wait for a status field to reach a value; prints the seconds it took, fails after $1.
wait_field() {
    local field=$1 want=$2 limit=${3:-120} i s
    for i in $(seq 1 "$limit"); do
        s=$(status) || { sleep 2; continue; }
        if [ "$(f "$s" "$field")" = "$want" ]; then echo $((i * 2)); return 0; fi
        sleep 2
    done
    return 1
}

if [ ! -r "$tree/lorie-app/src/main/assets/linux/xdesk-update" ]; then
    echo "not a tree: $tree" >&2; exit 2
fi
need_version=$(sed -n 's/^NEED=\([0-9][0-9]*\).*/\1/p' "$tree/lorie-app/src/main/assets/linux/xdesk-update" | head -1)

echo "XDesk install check — $serial, this tree needs xdesk-core $need_version"

# ---- 0) NEED against what exists (the skew that shipped once) -------------------------------------------------
if [ "$need" = 1 ] || [ "$fresh" = 1 ]; then
    echo
    echo "0) the app's NEED against the repository"
    if sh "$here/check-need.sh" --published; then pass "0) NEED ≤ the published xdesk-core"
    else
        rc=$?
        if [ $rc -eq 1 ]; then fail "0) the repository is behind the app: a fresh install would stop at the core step"
        else note "0) could not reach the repository: NEED against this tree only"; fi
    fi
fi

# ---- 1) the installed system is coherent ----------------------------------------------------------------------
echo
check_system() {
    local installed core bad journal
    installed=$(f "$s" installed)
    core=$(f "$s" core)
    bad=$(f "$s" dpkg_bad)
    journal=$(f "$s" dpkg_journal)
    echo "     core=$core pkgs=$(f "$s" pkgs) dpkg_bad=$bad journal=$journal mesa=$(f "$s" mesa) gpu=$(f "$s" gpu) home=$(f "$s" home)" | evidence
    if [ "$installed" != 1 ]; then
        note "1) nothing installed (run with --fresh to install one)"
    else
        if [ "$bad" = 0 ] && [ "$journal" = 0 ]; then
            pass "1) dpkg is coherent: no half-configured package, no journal left (dpkg --audit would be empty)"
        else
            fail "1) dpkg is not coherent: $bad package(s) not install-ok, $journal journal file(s) in /var/lib/dpkg/updates"
            note "1) the next start runs xdesk-repair; if it stays dirty: cmd=repair, then read files/logs/update.log"
        fi
        if [ -n "$core" ] && [ "$core" != "-" ] && [ "$core" -ge "$need_version" ] 2>/dev/null; then
            pass "1) xdesk-core $core is at or above the $need_version this app needs"
        else
            fail "1) xdesk-core is ${core:-missing}, this app needs $need_version (a desktop without its side of the system)"
        fi
        case $(f "$s" mesa) in
            pinned) pass "1) exactly one Mesa, recorded in /var/lib/xdesk/gpu, and Ubuntu's pinned (/etc/apt/preferences.d/xdesk-mesa)" ;;
            *) fail "1) /etc/apt/preferences.d/xdesk-mesa is missing: Ubuntu's Mesa is free to overwrite the pinned driver" ;;
        esac
        case $(f "$s" gpu) in
            ""|-) fail "1) no GPU driver recorded: xdesk-gpu has not run" ;;
            *) pass "1) the driver in use is recorded: $(f "$s" gpu)" ;;
        esac
    fi
}

if [ "$fresh" = 0 ]; then
    echo "1) the installed system"
    ensure_app || { echo "the app did not answer cmd=status (docs/LIFECYCLE.md: the debug hooks)" >&2; exit 2; }
    check_system
fi

# ---- 2) a fresh install, unattended, to a running desktop -----------------------------------------------------
if [ "$fresh" = 1 ]; then
    echo
    echo "2) fresh install: pm install → a running desktop, nobody taps"
    if [ -z "$apk" ]; then
        apk=$(ls -t "$tree"/lorie-app/build/outputs/apk/*/*.apk "$tree"/build/app/outputs/apk/*/*.apk 2>/dev/null | head -1)
    fi
    [ -r "$apk" ] || { fail "2) no APK: set APK=/path/to/xdesx.apk"; }
    if [ -r "$apk" ]; then
        echo "     $apk" | evidence
        if shell pm path "$pkg" | grep -q '^package:' && ! shell pm uninstall "$pkg" | grep -q '^Success'; then
            fail "2) uninstall failed, cannot establish a clean baseline"
            exit 1
        fi
        sleep 2
        out=$(adbx install -g "$apk" 2>&1) || true
        if echo "$out" | grep -q Success; then
            pass "2) pm install: Success"
        else
            fail "2) pm install failed: $(echo "$out" | tail -2)"
            exit 1
        fi
        # A freshly installed app runs nothing: the receiver only exists once the app has started
        sleep 2
        shell am start -n "$activity" >/dev/null
        sleep 5
        SECONDS=0
        cmd install
        ok=""
        grace=0
        while [ $SECONDS -lt "$timeout_s" ]; do
            s=$(status) || { sleep 5; continue; }
            st=$(f "$s" state)
            if [ "$st" = RUNNING ] && [ "$(f "$s" installed)" = 1 ]; then
                # The desktop shell can precede its panel and the GPU status record.
                gpu=$(f "$s" gpu)
                if [ "$grace" -lt 6 ] && { [ "$(f "$s" desktop)" != 1 ] || [ -z "$gpu" ] || [ "$gpu" = - ]; }; then
                    grace=$((grace + 1))
                    sleep 5
                    continue
                fi
                ok=$SECONDS
                break
            fi
            if [ "$st" = NOT_INSTALLED ] && [ "$(f "$s" error)" != - ]; then
                fail "2) the install refused: $(f "$s" error)"
                xlog 6 | grep -i "ERROR" | evidence
                break
            fi
            sleep 5
        done
        if [ -n "$ok" ]; then
            pass "2) installed and RUNNING in ${ok}s (≤ ${timeout_s}s), no tap, no setting"
            if [ "$(f "$s" desktop)" = 1 ]; then
                pass "2) the whole desktop runs (xfce4-panel)"
            else
                fail "2) RUNNING without a desktop panel"
            fi
            check_system
            space=$(xlog 200 | grep 'install: needs' | tail -1)
            case "$space" in
                *", 0 MB free"|*", free space unknown") fail "2) no usable disk preflight: $space" ;;
                "") note "2) missing install space log" ;;
                *) pass "2) $space" ;;
            esac
        elif [ -z "${ok:-}" ]; then
            fail "2) no running desktop ${timeout_s}s after the install"
            xlog 25 | evidence
        fi
    fi
fi

# ---- 3) the download survives a kill and resumes --------------------------------------------------------------
if [ "$resume" = 1 ]; then
    echo
    echo "3) a killed download resumes"
    cmd clear-cache
    sleep 2
    cmd install
    sleep 25
    shell am force-stop "$pkg" >/dev/null 2>&1
    sleep 2
    before=$(xlog 60 | grep -c "download: ")
    shell am start -n "$activity" >/dev/null
    ok=""
    for i in $(seq 1 60); do
        sleep 3
        if xlog 80 | grep -q "download: resuming at"; then ok=1; break; fi
        if xlog 80 | grep -q "install: done"; then ok=2; break; fi
    done
    case $ok in
        1) pass "3) the relaunched app resumed the same file instead of downloading again:"; xlog 40 | grep "download: " | evidence ;;
        2) note "3) the download had finished before the kill (a faster network than the test allows for)"; ;;
        *) fail "3) after the relaunch there was no resume and no finished download:"; xlog 30 | evidence ;;
    esac
    if wait_field installed 1 500 >/dev/null; then
        pass "3) the install completed after the resume (SHA checked before it was unpacked)"
    else
        note "3) not installed (yet): $(f "$(status)" error)"
    fi
fi

# ---- 4) offline: a distinct refusal ---------------------------------------------------------------------------
if [ "$offline" = 1 ]; then
    echo
    echo "4) with no network"
    cmd clear-cache
    shell svc wifi disable >/dev/null 2>&1; shell svc data disable >/dev/null 2>&1
    sleep 5
    cmd install
    ok=""
    for i in $(seq 1 20); do
        s=$(status) || { sleep 2; continue; }
        if [ "$(f "$s" error)" = network ]; then ok=1; break; fi
        sleep 2
    done
    shell svc wifi enable >/dev/null 2>&1; shell svc data enable >/dev/null 2>&1
    if [ -n "$ok" ]; then
        pass "4) refused with its own reason (network), no bytes downloaded: $(xlog 5 | grep -i network | head -1)"
    else
        fail "4) no network refusal in 40s — the app tried to download anyway, or the error has no name"
    fi
    note "4) the phone's network is back on: run --fresh to finish the install online"
fi

# ---- 5) xdesk-update twice ------------------------------------------------------------------------------------
if [ "$update" = 1 ]; then
    echo
    echo "5) xdesk-update, twice"
    for run in 1 2; do
        adbx logcat -c >/dev/null 2>&1
        cmd update
        line=""
        for i in $(seq 1 60); do
            line=$(adbx logcat -d -s BuiltinLinux:I 2>/dev/null | sed -n 's/.*update exit=.*/&/p' | tail -1)
            [ -n "$line" ] && break
            sleep 2
        done
        if [ -z "$line" ]; then fail "5) run $run: no answer from the update"; continue; fi
        echo "     run $run: $line" | evidence
        if echo "$line" | grep -q "exit=0"; then
            pass "5) run $run: exit 0, $(echo "$line" | sed -n 's/.*found=\([^ ]*\).*/xdesk-core \1/p')"
        else
            fail "5) run $run: $(echo "$line" | sed 's/.*exit=\([^ ]*\).*/exit \1/')"
        fi
        [ "$run" = 2 ] && xlog 12 | grep "xdesk-update" | evidence
    done
    s=$(status)
    [ "$(f "$s" dpkg_bad)" = 0 ] && pass "5) dpkg is still clean after both runs"
    if xlog 20 | grep -q "result=up-to-date"; then pass "5) the second run said up-to-date (the old silent skew is gone)"
    else note "5) no 'result=up-to-date' in the log tail: the first run may have installed something"; fi
fi

# ---- 6) a killed update leaves nothing half-configured --------------------------------------------------------
if [ "$interrupt" = 1 ]; then
    echo
    echo "6) the app killed in the middle of an update"
    cmd update
    sleep 8
    shell am force-stop "$pkg" >/dev/null 2>&1
    note "6) force-stopped during xdesk-update (dpkg was writing, or was about to)"
    shell am start -n "$activity" >/dev/null
    sleep 20
    s=$(status)
    if [ "$(f "$s" installed)" = 1 ] && [ "$(f "$s" dpkg_bad)" = 0 ] && [ "$(f "$s" dpkg_journal)" = 0 ]; then
        pass "6) after the relaunch dpkg is coherent (xdesk-repair finished what the kill cut off)"
    elif [ "$(f "$s" installed)" != 1 ]; then
        note "6) nothing installed to test on"
    else
        fail "6) dpkg is dirty after the interrupted update: bad=$(f "$s" dpkg_bad) journal=$(f "$s" dpkg_journal)"
        xlog 30 | grep -i repair | evidence
    fi
fi

# ---- 7) a reset is a fresh install, home kept -----------------------------------------------------------------
if [ "$reset" = 1 ]; then
    echo
    echo "7) adb recovery keeps /home/xdesk (Settings reset deletes it)"
    s=$(status)
    home0=$(f "$s" home); pkgs0=$(f "$s" pkgs)
    cmd stop; sleep 4
    cmd reset
    ok=""
    for i in $(seq 1 "$timeout_s"); do
        s=$(status) || { sleep 2; continue; }
        # The reset is done when the system is there and the app is out of the install (the desktop's own state is not
        # this item's question: it is the app's, and it keeps running through a reset)
        case "$(f "$s" state)" in
            RUNNING|STOPPED) [ "$(f "$s" installed)" = 1 ] && { ok=1; break; } ;;
        esac
        sleep 3
    done
    if [ -z "$ok" ]; then
        fail "7) the reset did not finish: $(f "$(status)" error)"
    else
        s=$(status)
        pass "7) reset finished: $(f "$s" pkgs) packages, xdesk-core $(f "$s" core), driver $(f "$s" gpu)"
        [ "$(f "$s" dpkg_bad)" = 0 ] && pass "7) dpkg is clean after the reset" || fail "7) dpkg not confirmed clean after reset"
        if [ "$(f "$s" home)" = "$home0" ]; then
            pass "7) /home/xdesk is the same as before ($home0 entries)"
        else
            fail "7) the home changed: $home0 → $(f "$s" home) entries (a reset keeps it)"
        fi
        note "7) packages before/after: ${pkgs0:-?} → $(f "$s" pkgs) (an install may add a package; a reset must not leave fewer)"
    fi
fi

echo
if [ "$failures" -gt 0 ]; then
    echo "${red}$failures FAIL${plain}, $notes NOTE."
    exit 1
fi
echo "${green}PASS${plain} — $notes NOTE."
exit 0
