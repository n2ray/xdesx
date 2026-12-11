#!/bin/bash
# Acceptance: a stock Android 16 / HyperOS phone keeps the built-in desktop alive, one session at a time.
#
# Run it from a machine with adb (the phone over Wi-Fi debugging or USB):
#
#   linux/check/lifecycle-check.sh                  # everything but the soak
#   linux/check/lifecycle-check.sh --soak 60        # and one hour in the background
#   XDESX_SERIAL=192.168.1.9:5555 linux/check/lifecycle-check.sh
#   linux/check/lifecycle-check.sh --guest          # inside the desktop's terminal: the guest-side items only
#
# It changes state on purpose (it starts the desktop, presses the power button, kills the app): that is what a
# lifecycle check has to do. It installs nothing and touches no settings except the two exemptions through the app
# itself (item b), which is the must-have.
#
# Every item is one must-have of the 1.0 bar (survey 8.6), and each says what it measured:
#   a) the desktop runs with the app in the background - the app's own desktop at :19 (XdesxRuntime: its session.sh,
#      the X server that shell started, its panel), which is what the phone draws, under one foreground service declared
#      specialUse, and the guest runs one session at most (survey 8.2). Opening the app is what starts the desktop.
#   b) the two Android exemptions the session needs — and *how* (device_config, the AOSP setting, or a hand-tuned phone
#      is not an answer: PASS names the source, and says when the setting was left alone). The battery one is a setting
#      the owner grants in the app (性能与电源 › 后台与电量): not granted is a NOTE naming that screen, and item b fails
#      only on what 8b asks of the app — that it reads the exemption and says when it is missing
#   c) with the screen off the phone reaches Asleep or Dozing in 2 minutes and no wake lock of ours is held (Dozing is
#      an Always-On Display's asleep: the screen is off, the display just never lets mWakefulness say Asleep)
#   d) children: a killed app leaves no orphan process, and one relaunch brings the desktop back - drawn (its panel up),
#      from one native desktop (:19), not a second one beside the shell the killed app left
#   e) killing the desktop's X server is reported within 5 s, the rest of the desktop is ended with it, and it is never
#      restarted by itself
#   f) the CPU clocks are read at every start and said once
#   g) N minutes in the background: still the same session, same process set (no phantom-killer trimming)
#   h) the injection service comes back by itself after it is killed — the path an app update takes (the update deletes
#      the APK the old process runs from, so the service is gone and a fresh install's version must be started again).
#      It must not cost a pairing: with the key that is already there, a start is enough. Every decision of that start is
#      one XdesxShell line.
#   i) a stop (the notification's) ends every process of the guest's session - the Burrow loaders and their trees, the
#      video helper, the sound and camera daemons - and leaves the app's own desktop (:19) alone: one of it, with the X
#      server it started, still drawn (a shell without its X draws nothing; two shells are two desktops over one X). A
#      daemon left behind holds the sockets of a /tmp that is cleared under it. The SSH server is the one exception the
#      design has (its switch in the settings keeps it as the way in without a screen), and the app names its pids in
#      `sshpids=`, so item i tells that from a leak instead of guessing by name.
#   j) (--guest only) the system's own names: the desktop's account is xdesx and nothing calls itself xdesk any more, its
#      home is /home/xdesx with /home/xdesk left as a symlink to it, /etc/hostname says xdesx, and the old repository,
#      key and profile.d file are gone. This is what the migration from before 1.0.0 has to leave behind.
set -u

serial=${XDESX_SERIAL:-100.87.29.44:5555}
pkg=io.github.n2ray.xdesx
action=io.github.n2ray.xdesx.BUILTIN_LINUX
activity=$pkg/com.termux.x11.XdesxActivity
guest=0
soak=0
while [ $# -gt 0 ]; do
    case $1 in
        --soak) soak=${2:-60}; shift ;;
        --guest) guest=1 ;;
        -h|--help) sed -n '1,40p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
failures=0; notes=0
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
# What only a human can judge, or only adb from a computer can see: the gate's table says "not verified", not PASS.
manual() { echo "MANUAL $*"; }
evidence() { sed -e 's/^/     /'; }

adbx() { adb -s "$serial" "$@"; }
shell() { adb -s "$serial" shell "$@" 2>/dev/null; }

if [ "$guest" = 0 ]; then
    if ! command -v adb >/dev/null 2>&1; then
        echo "No adb here. In the desktop's terminal run: $0 --guest" >&2
        exit 2
    fi
    if ! adbx get-state >/dev/null 2>&1; then
        echo "No phone at $serial (XDESX_SERIAL to name another; adb devices lists them)" >&2
        exit 2
    fi
fi

# ---- the app's own answer, read once per question --------------------------------------------------------------
# BuiltinLinux.statusLine() is logged at Log.i("BuiltinLinux"): key=value, one line, everything an item asserts.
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
# field NAME of a status line
f() { printf '%s\n' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p" | head -1; }

# The app's uid. Everything of the built-in Linux runs as it (Burrow runs each program as the app, and no other app
# shares the uid), so "the session's processes" is that uid minus the app's own process - the app's own definition
# (BuiltinLinux.ours).
app_uid() { shell ps -A -o UID,NAME | awk -v p="$pkg" '$2 == p { print $1; exit }'; }
# Everything of that uid that is not the app's own process: PID and name, one per line.
uid_processes() { shell ps -A -o UID,PID,NAME | awk -v u="$1" -v p="$pkg" '$1 == u && $3 != p { print $2, $3 }' | tr -d '\r'; }
# The app's user, as `ps -ef` names it: its UID column is the name (the guest's "xdesx" here), not the number
# `ps -A -o UID` prints.
app_user() { shell ps -ef | awk -v p="$pkg" 'index($0, p) > 0 { print $1; exit }' | tr -d '\r'; }
# How many processes of that user have $2 in their command line. A name cannot tell them apart - session.sh, the desktop
# of beta.48's black screen, is the kernel's "sh", which the app's own shell is too - so this reads `ps -ef`, whose CMD
# column is the whole argv (that is the format the phone printed that process table in).
user_cmd_count() { shell ps -ef | awk -v u="$1" -v m="$2" '$1 == u && index($0, m) > 0' | wc -l | tr -d ' '; }

# The receiver is registered by the app process: a dead app answers nothing, so start it first (and give it time)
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

# The desktop is the app's own (XdesxRuntime's, at :19), so opening the app is starting it: onCreate starts it, and
# onNewIntent starts it again when it is not running (nothing restarts a desktop that ended by itself).
start_desktop() { shell am start -n "$activity" >/dev/null; }
to_background() { shell input keyevent KEYCODE_HOME >/dev/null; sleep 2; }

echo "xdesx lifecycle check — $([ "$guest" = 1 ] && echo "guest" || echo "adb $serial")"
if [ "$guest" = 0 ]; then
    ensure_app || { echo "The app did not answer cmd=status: is this the build with the checklist hooks? (docs/LIFECYCLE.md)" >&2; exit 2; }
    echo "     $(echo "$s" | cut -c1-150)…"
fi

# ---- a) a running desktop, under a foreground service, with the app in the background -------------------------
echo
echo "a) a desktop that runs while the app is in the background"
if [ "$guest" = 1 ]; then
    # Inside the guest: the container's side of "the desktop is there". The desktop itself - the X server, the window
    # manager and the panel - is the app's, outside this container (0.3.x's XFCE desktop was inside it), so the pgrep of
    # them belongs to the adb side. What this shell can tell is whether the X server it draws on answers.
    # The Android side (foreground service, home button) needs adb and is worth nothing here.
    if xdpyinfo >/dev/null 2>&1; then pass "a) the desktop's X server answers on ${DISPLAY:-<no DISPLAY>}"
    else fail "a) no X server answers on ${DISPLAY:-<no DISPLAY>}: this shell draws on nothing"; fi
    # The desktop's X server is what this shell is a client of: its socket is named after $DISPLAY (X19 for the app
    # session's :19). Over SSH there is no DISPLAY and no socket, which is the failure this reports - the rest of the
    # guest-side items (b) to j)) still run there.
    xdisplay=${DISPLAY:-}; xdisplay=${xdisplay#*:}; xdisplay=${xdisplay%%.*}
    if [ -n "${DISPLAY:-}" ] && [ -e "/tmp/.X11-unix/X$xdisplay" ]; then
        pass "a) the X server's socket for $DISPLAY is there (/tmp/.X11-unix/X$xdisplay)"
    else
        fail "a) no /tmp/.X11-unix/X${xdisplay:-<no DISPLAY>}: this shell has no X server of the session"
    fi
    manual lifecycle/a "the foreground service, a desktop in the background and a browser: run it from the host with adb"
else
    state=$(f "$s" state)
    start_desktop
    for i in $(seq 1 60); do
        s=$(status) || break
        [ "$(f "$s" state)" = RUNNING ] && [ "$(f "$s" desktop)" = 1 ] && break
        sleep 2
    done
    to_background
    s=$(status)
    state=$(f "$s" state)
    uid=$(app_uid); user=$(app_user)
    if [ "$state" = RUNNING ] && [ "$(f "$s" desktop)" = 1 ]; then
        pass "a) the desktop is RUNNING with xdesx in the background, its window manager and its panel with it"
    elif [ "$state" = RUNNING ]; then
        # beta.48: the X server was there and the session of the desktop was not, so the screen was black but for the
        # pointer, the app called that RUNNING, and only a force-stop brought it back.
        fail "a) RUNNING with desktop=0 (no xfce4-panel): an X server with nothing drawn on it, not a desktop"
    else
        fail "a) the desktop did not come up: state=$state error=$(f "$s" error)"
    fi
    # The app's own desktop is XdesxRuntime's: one session.sh and the one X server it starts at :19. Two of them, or a
    # shell whose X is gone, is a desktop attached to its own old X.
    native=$(user_cmd_count "$user" "/files/xd/session.sh"); x19=$(user_cmd_count "$user" "xdesx-x11")
    if [ "$native" = 1 ] && [ "$x19" = 1 ]; then
        pass "a) one native desktop (:19) with the X server it started"
    else
        fail "a) $native native desktops (:19 session.sh) and $x19 X servers of them: the app's own desktop is one, and it has its X"
    fi
    # isForeground=true foregroundId=7140 types=0x40000002 …  (0x40000000 = FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
    fg=$(shell dumpsys activity services "$pkg" | sed -n 's/.*isForeground=true foregroundId=\([0-9]*\) types=0x\([0-9A-Fa-f]*\).*/\1 0x\2/p')
    if [ -z "$fg" ]; then
        fail "a) no foreground service for the desktop (it would be frozen in the background)"
    else
        echo "$fg" | sed 's/^/     notification /' | evidence
        services=$(printf '%s\n' "$fg" | grep -c .)
        if [ "$services" = 1 ]; then
            pass "a) one foreground service keeps the session alive (one system, one session)"
        else
            fail "a) $services foreground services for one system: the desktop and the app session are two sessions of one rootfs"
        fi
        special=1
        while read -r id hex; do
            [ $(( hex & 0x40000000 )) -ne 0 ] || special=0
        done <<< "$fg"
        if [ "$special" = 1 ]; then
            pass "a) the service declares specialUse (the desktop of a system this app owns)"
        else
            fail "a) the foreground service has no specialUse type: on Android 14+ that start can be refused"
        fi
    fi
    # One system, one session: the guest runs one session (XdesxLinux, the programs on xdesx's :19) over one rootfs,
    # /dev/shm, home and dpkg, so two of them is what survey 8.2 found and nothing noticed. The app's own desktop is
    # not one of them: it is the app's, and it runs while the app does. The panel asks for the session while it comes up
    # (linux-warm), so an installed system is given a moment before the count is judged.
    if [ "$(f "$s" installed)" = 1 ]; then
        for i in $(seq 1 10); do
            [ "$(f "$s" sessions)" = 1 ] && break
            sleep 2; s=$(status) || break
        done
    fi
    sessions=$(f "$s" sessions)
    case ${sessions:-?} in
        1) pass "a) exactly one session of the system runs (sessions=1)" ;;
        0) note "a) no session of the system runs yet (sessions=0): the panel asks for one while it comes up (linux-warm), and a system that is not installed has none" ;;
        *) fail "a) ${sessions:-?} sessions run at once: they share one rootfs, /dev/shm and home" ;;
    esac
fi

# ---- b) the exemptions, verified, and how they are in force ----------------------------------------------------
echo
echo "b) what Android may do to a session in the background"
if [ "$guest" = 1 ]; then
    manual lifecycle/b "the exemptions need adb (settings, device_config, deviceidle): run it from a computer - the battery one is the owner's setting, and the app has to say whether it is in force"
else
flag=$(shell settings get global settings_enable_monitor_phantom_procs | tr -d '\r')
limit=$(shell device_config get activity_manager max_phantom_processes | tr -d '\r')
echo "     settings_enable_monitor_phantom_procs=${flag:-null}  activity_manager.max_phantom_processes=${limit:-null}" | evidence
if [ -n "${limit:-}" ] && [ "$limit" != null ] && [ "$limit" -gt 1000 ] 2>/dev/null; then
    pass "b) Android's child-process limit is raised through device_config ($limit): the desktop's processes are not trimmed"
    if [ "${flag:-null}" = null ] || [ "${flag:-null}" = 1 ]; then
        pass "b) settings_enable_monitor_phantom_procs left as the ROM has it (${flag:-null}) — the HyperOS path, which the 1.0 bar asks for"
    fi
elif [ "${flag:-}" = 0 ]; then
    pass "b) the AOSP child-process switch is off (settings_enable_monitor_phantom_procs=0)"
else
    n=$(f "$s" procs)
    fail "b) Android will trim this app's child processes above 32 (monitoring ${flag:-unknown}, limit ${limit:-unknown}, $n processes now)"
    note "b) the app raises the limit itself through its shell service (device_config max_phantom_processes); no shell answered, so pair it on the activation page — on AOSP, Developer options › 禁用子进程限制 is the same switch"
fi
if shell dumpsys deviceidle whitelist | grep -q "$pkg"; then
    pass "b) the battery exemption is there (doze and standby leave the app alone)"
else
    # A setting the owner grants, not a build failure: 8b asks that the app *asks* for and reads whatever exemption it
    # needs, in one screen, and says when it is missing. So a missing exemption is a NOTE that names the screen - and
    # an app that does not read it (or claims it is there) is what fails here.
    sb=$(status) || sb=""
    case $(f "$sb" battery) in
        OFF) note "b) the battery exemption is not granted - a setting the owner gives in the app: settings › 性能与电源 › 后台与电量 › 去开启 (it opens the system's one dialog). Without it Doze suspends the app's network and its updates; the app reads it and says OFF" ;;
        ON)  fail "b) the app says the battery exemption is on, the system does not have the app whitelisted (dumpsys deviceidle whitelist): one of the two is wrong" ;;
        *)   fail "b) the app neither reads nor says the battery exemption (battery=$(f "$sb" battery) in its status line): 8b needs the app to offer it and to say when it is missing" ;;
    esac
fi
if [ "$guest" = 0 ]; then
    phantom=$(f "$s" phantom)
    case $phantom in
        ON) pass "b) the app agrees on the child-process limit: it reads the system's answer itself and says ON" ;;
        *) fail "b) the app reads child processes as ${phantom:-?}: it must say ON when the system says so" ;;
    esac
fi
fi

# ---- c) screen off is a real idle -----------------------------------------------------------------------------
echo
echo "c) the screen off is an idle, not a 5 fps desktop"
if [ "$guest" = 1 ]; then
    manual lifecycle/c "the screen-off idle needs adb (the power manager): run it from a computer"
elif [ "${XDESX_NO_SCREEN_OFF:-0}" = 1 ]; then
    # Unattended runs: turning the screen off locks a phone with a PIN, and nobody is there to unlock it
    manual lifecycle/c "not run (XDESX_NO_SCREEN_OFF=1): it turns the screen off, which locks a phone with a PIN - run it with someone at the phone"
else
    wake=$(f "$s" wake)
    if [ -n "$wake" ] && [ "$wake" != - ]; then
        note "c) xdesx holds a wake lock before the test ($wake): the user's keep-awake switch, or sound playing"
    fi
    out=$(shell dumpsys power | sed -n 's/.*mWakefulness=\([A-Za-z]*\).*/\1/p' | head -1)
    echo "     mWakefulness before: $out" | evidence
    shell input keyevent KEYCODE_POWER >/dev/null
    asleep=""; out="" ; i=0
    while [ $i -lt 24 ]; do
        sleep 5; i=$((i + 1))
        out=$(shell dumpsys power | sed -n 's/.*mWakefulness=\([A-Za-z]*\).*/\1/p' | head -1)
        # Dozing is asleep on a phone with Always-On Display: the screen is off, the panel keeps the last frame, and
        # the wakefulness never reaches Asleep because the display is still driven (HyperOS). Asleep is the other
        # phone's answer to the same state.
        case $out in Asleep|Dozing) asleep=$((i * 5)); break ;; esac
    done
    if [ -n "$asleep" ]; then
        pass "c) the phone is $out ${asleep}s after the screen went off (inside the 2 minutes)"
        [ "$out" = Dozing ] && note "c) Dozing is this phone's asleep: its Always-On Display stays lit, so mWakefulness never says Asleep; the screen is off and no wake lock of xdesx is held (below)"
    else
        fail "c) still '$out' 120s after the screen went off: something holds the phone awake"
    fi
    # Not an assertion of its own (a sleeping phone still runs other apps): what the item's title is about - a desktop
    # that idles rather than drawing 5 frames a second - said as the number the app's processes cost while asleep
    cpu=$(shell dumpsys cpuinfo | awk -v p="/$pkg:" 'index($2,p) > 0 { print $1; exit }')
    echo "     the app's CPU share with the screen off: ${cpu:-unreadable}" | evidence
    if shell dumpsys power | sed -n '/^Wake Locks: size=/,/^$/p' | grep -q "xdesx:"; then
        fail "c) a wake lock of xdesx is held with the screen off:"
        shell dumpsys power | sed -n '/^Wake Locks: size=/,/^$/p' | grep "xdesx:" | evidence
    else
        pass "c) no wake lock of xdesx is held with the screen off"
    fi
    s2=$(status)
    if [ "$(f "$s2" state)" = RUNNING ]; then
        pass "c) the desktop is still RUNNING with the screen off (asleep, not stopped)"
    else
        fail "c) the desktop ended when the screen went off: state=$(f "$s2" state)"
    fi
    # back to the user: wake, dismiss the keyguard (a test phone has none), and the desktop is where it was
    shell input keyevent KEYCODE_WAKEUP >/dev/null; shell wm dismiss-keyguard >/dev/null 2>&1
    shell input keyevent KEYCODE_MENU >/dev/null 2>&1
    sleep 2
    if [ "$(shell dumpsys power | sed -n 's/.*mWakefulness=\([A-Za-z]*\).*/\1/p' | head -1)" = Awake ]; then
        pass "c) the screen came back on and the phone is Awake again"
    else
        note "c) the screen did not come back by itself: wake it by hand and rerun"
    fi
fi

# ---- d) a killed app leaves nothing behind, and one relaunch restores the desktop -----------------------------
echo
echo "d) a killed app: no orphans, one relaunch restores the desktop"
if [ "$guest" = 1 ]; then
    manual lifecycle/d "a killed app leaves no orphan and one relaunch restores the desktop: needs adb (kill/start), run it from a computer"
else
    to_background
    uid=$(app_uid); user=$(app_user)
    shell am kill "$pkg" >/dev/null 2>&1
    sleep 3
    if shell pidof "$pkg" >/dev/null 2>&1; then
        # An app with a foreground service is not "safe to kill" for am kill: force-stop is what an OEM cleaner does
        shell am force-stop "$pkg" >/dev/null 2>&1
        sleep 3
        note "d) am kill refused (the foreground service protects it); used force-stop, which is what a cleaner does"
    fi
    leftovers=$([ -n "$uid" ] && uid_processes "$uid")
    if [ -z "$uid" ]; then
        fail "d) the app's uid could not be read (it was not running): no orphan could be told from it"
    elif [ -z "$leftovers" ]; then
        pass "d) no process of the session outlived the app (uid $uid is empty: the app itself is gone too)"
    else
        fail "d) processes outlived the app (an orphan holds the session's files):"
        printf '%s\n' "$leftovers" | evidence
    fi
    shell am start -n "$activity" >/dev/null
    ok=""
    for i in $(seq 1 30); do
        sleep 2
        s=$(status) || continue
        [ "$(f "$s" state)" = RUNNING ] && [ "$(f "$s" desktop)" = 1 ] && { ok=$((i * 2)); break; }
    done
    if [ -n "$ok" ]; then
        pass "d) one relaunch had the desktop RUNNING again and drawn (panel up) in ${ok}s"
    else
        fail "d) after the relaunch the desktop did not come back drawn: state=$(f "$s" state) desktop=$(f "$s" desktop) error=$(f "$s" error)"
    fi
    # A killed app takes its own desktop with it (it is the app's): the relaunch starts one, not a second one beside the
    # session.sh of the app that was killed, which no X of its own could be left for.
    native=$(user_cmd_count "$user" "/files/xd/session.sh"); x19=$(user_cmd_count "$user" "xdesx-x11")
    if [ "$native" = 1 ] && [ "$x19" = 1 ]; then
        pass "d) the relaunch left one native desktop (:19), with the X server it started"
    else
        fail "d) after the relaunch: $native native desktops (:19 session.sh), $x19 X servers of theirs (one of each is a desktop)"
    fi
fi

# ---- e) the X server's death is reported and never restarted --------------------------------------------------
echo
echo "e) X dying is said, not hidden"
if [ "$guest" = 1 ]; then
    manual lifecycle/e "X dying is reported in 5 s and never restarted: needs adb (kill-x, logcat) - run it from a computer"
else
    start_desktop; sleep 5
    shell am broadcast -a "$action" --es cmd kill-x >/dev/null
    t0=$(date +%s); seen=""
    while [ $(( $(date +%s) - t0 )) -lt 10 ]; do
        sleep 0.5
        s=$(status) || continue
        st=$(f "$s" state)
        if [ "$st" != RUNNING ]; then seen=$(( $(date +%s) - t0 )); break; fi
    done
    if [ -n "$seen" ] && [ "$seen" -le 5 ]; then
        pass "e) the app said the desktop stopped ${seen}s after the X server died (≤5 s)"
    elif [ -n "$seen" ]; then
        fail "e) the death took ${seen}s to be reported (must be ≤5 s)"
    else
        fail "e) the app still said RUNNING 10s after the X server was killed"
    fi
    sleep 30
    s=$(status)
    if [ "$(f "$s" state)" = RUNNING ]; then
        fail "e) the desktop restarted itself after X died (it must only start when the user asks)"
    else
        pass "e) nothing restarted it: state=$(f "$s" state) 30s later"
    fi
    start_desktop
fi

# ---- f) the clocks are read at every start --------------------------------------------------------------------
echo
echo "f) the CPU clocks"
if [ "$guest" = 1 ]; then
    # Readable in the container too (/sys is the phone's): the caps themselves, without the app's answer
    caps=""
    for c in 0 6 7; do
        m=$(cat "/sys/devices/system/cpu/cpu$c/cpufreq/scaling_max_freq" 2>/dev/null)
        t=$(cat "/sys/devices/system/cpu/cpu$c/cpufreq/cpuinfo_max_freq" 2>/dev/null)
        [ -n "$m" ] && [ -n "$t" ] && caps="$caps cpu$c $((m / 1000))/$((t / 1000))"
    done
    if [ -n "$caps" ]; then note "f) clock caps right now:$caps (the app's own report needs adb)"
    else note "f) no cpufreq here (the kernel does not expose it): run it from the host"; fi
    manual lifecycle/f "that the app read the clock caps at its start and reports them once: needs adb (the status line's cpu=)"
else
caps=$(f "$s" cpu)
case $caps in
    ""|unknown) fail "f) the app does not read the CPU clocks at a start" ;;
    capped*) pass "f) read at the last start, and the phone is capping them: ${caps//:/ }"
             note "f) a HyperOS phone caps the prime cores outside Game Turbo; the app now says so" ;;
    full*) pass "f) read at the last start: ${caps//:/ }" ;;
    *) note "f) cpu=$caps" ;;
esac
fi

# ---- g) the background soak -----------------------------------------------------------------------------------
echo
echo "g) $soak minutes in the background"
if [ "$soak" -le 0 ]; then
    manual lifecycle/g "the background soak (the 1.0 hour) was not run: --soak 60, or all.sh --long"
elif [ "$guest" = 1 ]; then
    manual lifecycle/g "the background soak needs adb (the app's status): run it from a computer"
else
    start_desktop; sleep 5
    to_background
    s0=$(status); p0=$(f "$s0" procs); r0=$(f "$s0" rss_mb); lost=""
    pass "g) starting the soak with $p0 processes, $r0 MB, desktop=$(f "$s0" desktop)"
    i=0
    while [ $i -lt "$soak" ]; do
        sleep 60; i=$((i + 1))
        s=$(status) || { lost="$i: no answer"; break; }
        if [ "$(f "$s" state)" != RUNNING ]; then
            lost="$i: state=$(f "$s" state) error=$(f "$s" error)"
            break
        fi
        printf '     %2d min  procs=%s rss=%s MB  wake=%s\n' "$i" "$(f "$s" procs)" "$(f "$s" rss_mb)" "$(f "$s" wake)"
    done
    if [ -n "$lost" ]; then
        fail "g) the session was lost at minute $lost"
    else
        s=$(status)
        pass "g) still RUNNING after $soak minutes in the background ($(f "$s" procs) processes, $(f "$s" rss_mb) MB)"
        if [ "$(f "$s" procs)" -gt $((p0 + 10)) ] 2>/dev/null; then
            note "g) $(( $(f "$s" procs) - p0 )) processes appeared during the soak: check them by hand"
        fi
    fi
fi

# ---- h) an update must not cost the desktop: the app starts the injection service again by itself ------------------
# An APK update deletes the file the running service executes, so the service is gone (ShellServer exits when its APK
# is gone) and the new install's version has to be started. Killing the service here is the same event without an
# install, and the phone must come back without the pairing page.
echo
echo "h) the injection service comes back by itself"
if [ "$guest" = 1 ]; then
    manual lifecycle/h "an APK update must not cost the desktop: needs adb (kill xdesx_shell, pidof) - run it from a computer"
elif ! shell pidof xdesx_shell >/dev/null 2>&1; then
    note "h) no injection service is running (a Shizuku phone, or one whose wireless debugging was never paired): nothing to kill"
else
    shell am start -n "$activity" >/dev/null 2>&1; sleep 3
    before=$(shell pidof xdesx_shell | tr -d '\r')
    wireless=$(shell settings get global adb_wifi_enabled | tr -d '\r')
    shell pkill xdesx_shell >/dev/null 2>&1
    sleep 2
    if shell pidof xdesx_shell >/dev/null 2>&1; then
        note "h) the service is still there (pid $(shell pidof xdesx_shell | tr -d '\r')): adb is not the shell user here, so nothing was killed"
    else
        t0=$(date +%s); back=""
        while [ $(( $(date +%s) - t0 )) -lt 90 ]; do
            sleep 3
            now=$(shell pidof xdesx_shell 2>/dev/null | tr -d '\r')
            [ -n "$now" ] && { back=$(( $(date +%s) - t0 )); break; }
        done
        if [ -n "$back" ]; then
            pass "h) a killed injection service (pid $before) was started again by the app in ${back}s (pid $now); wireless debugging was ${wireless}"
            note "h) look at the phone: only the touchpad, not the pairing page (激活注入服务) — a pairing must not be asked for"
            if [ "$(shell logcat -d -t 400 -s XdesxShell | grep -c 'start: ')" = 0 ]; then
                note "h) the app logged no decision of that start: it must say why it started the server (tag XdesxShell)"
            fi
        else
            fail "h) 90s after the injection service died the app had not started it again: an app update costs the desktop"
            note "h) wireless debugging was ${wireless}; logcat -d -s XdesxShell says why"
        fi
    fi
fi

# ---- i) a stop ends every process of the session ----------------------------------------------------------------
# The guest's programs run under Burrow loaders, one tree per session part, and none of them may outlive the stop: /tmp
# is cleared before the next session, so a sound server or a camera daemon left behind is a session with no microphone
# and no camera. Asserted by name, because a name is all adb sees of another uid's processes (the guest's own names
# are among the app shell's: xfce4-panel is both). The other direction is asserted too: the app's own desktop - the :19
# window the phone shows, which XdesxRuntime starts and only the user starts again - must still be there and drawn. A
# stop is the session's end, not the app's; the phone is left as it was found.
echo
echo "i) a stop ends every process of the session"
if [ "$guest" = 1 ]; then
    manual lifecycle/i "a stop ends every process of the session: needs adb (the stop, the app's process table) - run it from a computer"
else
    # Two opens in a row, without waiting for the first to come up: that is the pair of starts beta.50 ran as two
    # desktops - one from onCreate, one from the reopen that reaches onNewIntent a moment later. A start while one is
    # starting is not a start, so the count below is still one.
    start_desktop; start_desktop; sleep 5
    s=$(status) || s=""
    uid=$(app_uid); user=$(app_user)
    if [ "$(f "$s" sessions)" != 1 ]; then
        note "i) no session of the system runs before the stop (sessions=$(f "$s" sessions)): nothing of its own to end, and the desktop must survive the stop all the same"
    fi
    shell am broadcast -a "$action" --es cmd stop >/dev/null
    ended=""; sessions=""
    for i in $(seq 1 30); do
        sleep 1
        s=$(status) || continue
        sessions=$(f "$s" sessions)
        [ "$sessions" = 0 ] && { ended=$i; break; }
    done
    if [ -n "$ended" ]; then
        pass "i) the app counts no session ${ended}s after the stop (sessions=0): the session ended"
    else
        fail "i) the app still counts a session 30s after the stop: sessions=${sessions:-?} error=$(f "$s" error)"
    fi
    if [ -z "$uid" ]; then
        fail "i) the app's uid could not be read (nothing of it ran before the stop)"
    else
        # A Burrow loader, the video helper, and the daemons that hold the session's sockets
        left=$(shell ps -A -o UID,PID,NAME | awk -v u="$uid" \
            '$1 == u && $3 ~ /^(libburrow\.so|libtermux_va\.so|pipewire|pipewire-pulse|wireplumber|xdesx-audiod|xdesx-camera|xdg-desktop-portal|xdg-permission-store|sshd)/ { print $2, $3 }' | tr -d '\r')
        # The SSH server is kept by a stop while its switch is on (device page › 远程登录 (SSH)): the app names those
        # pids in its status line (sshpids=), so they are the one kind of leftover that is the design, not a leak —
        # and while anything of ours runs, /tmp is not cleared (BuiltinLinux.clearSystemTmp), so nothing sits under a
        # cleared /tmp. Everything else that outlived the stop is what this item fails on.
        s=$(status) || s=""
        sshpids=$(f "$s" sshpids)
        leaks=""; kept=""
        while read -r pid name; do
            [ -n "$pid" ] || continue
            case ",${sshpids:-}," in
                *",$pid,"*) kept="$kept $pid($name)" ;;
                *) leaks="$leaks $pid($name)" ;;
            esac
        done <<< "$left"
        if [ -z "$leaks" ]; then
            pass "i) nothing of the session outlived the stop: no loader, no video helper, no sound server, no camera, no sshd"
        else
            n=$(printf '%s\n' $leaks | grep -c .)
            fail "i) $n process$([ "$n" = 1 ] || echo es) of the session outlived the stop (holding its sockets while /tmp is cleared):"
            printf '%s\n' $leaks | evidence
        fi
        if [ -n "$kept" ]; then
            note "i) the SSH server stayed, as the switch says (ssh=$(f "$s" ssh)):$kept — 远程登录 (SSH) is on in the settings; its own switch ends it. /tmp is kept while it runs"
        fi
        # The app's own desktop (:19) is the app's, not the session's, so a stop keeps it - one of it, and with the X
        # server it started. A shell whose X is gone draws nothing and nothing starts it again; two shells are two
        # desktops over one X (beta.48 left a desktop of an earlier start beside the current one, beta.50 started two at
        # once: xfwm4 under one shell and the panel under the other, which is a drawn desktop of neither).
        native=$(user_cmd_count "$user" "/files/xd/session.sh"); x19=$(user_cmd_count "$user" "xdesx-x11")
        case "$native:$x19" in
            1:1) pass "i) one native desktop (:19) survived the stop with its own X server, and a second open of the app is not a second start: a stop is the session's end, not the app's" ;;
            0:*) fail "i) the app's own desktop (:19) went with the stop: nothing starts it again" ;;
            *:0) fail "i) $native native desktops (:19 shells) and none of their X servers: a desktop attached to a dead X, nothing drawn on it" ;;
            *)   fail "i) $native native desktops (:19 shells) and $x19 X servers of theirs: one desktop, one X" ;;
        esac
        # Two desktops can also be one shell each with one X each, the window manager of the first and the panel of the
        # second: the process table says whose children they are. One desktop is one session, so both are the shell's.
        table=$(shell ps -A -o UID,PPID,PID,ARGS | tr -d '\r')
        one=$(printf '%s\n' "$table" | awk -v u="$uid" '$1 == u && index($0, "/files/xd/session.sh") > 0 { print $3; exit }')
        drawn=$(printf '%s\n' "$table" | awk -v u="$uid" '$1 == u && (index($0, "xfwm4") > 0 || index($0, "xfce4-panel") > 0) { n++ } END { print n + 0 }')
        under=$(printf '%s\n' "$table" | awk -v u="$uid" -v s="$one" '$1 == u && $2 == s && (index($0, "xfwm4") > 0 || index($0, "xfce4-panel") > 0) { n++ } END { print n + 0 }')
        if [ -n "$one" ] && [ "$drawn" = 2 ] && [ "$under" = 2 ]; then
            pass "i) the window manager and the panel are children of that one shell ($under of $drawn): a desktop is one session"
        else
            fail "i) $under of the app's $drawn window manager and panel processes are children of the desktop's one shell: a desktop is one session (beta.50's two starts)"
        fi
    fi
    # The phone is left as it was found - and with something drawn on it: a desktop that only says RUNNING (an X server
    # with no session, beta.48) leaves the next person at a black screen.
    s=$(status) || s=""
    if [ "$(f "$s" state)" = RUNNING ] && [ "$(f "$s" desktop)" = 1 ]; then
        pass "i) the desktop is still drawn after the stop (RUNNING, panel up): the phone is left as it was found"
    else
        fail "i) after the stop the desktop is $(f "$s" state) with desktop=$(f "$s" desktop): the phone is left with a black screen"
    fi
fi

# j) The system's own names, guest side: the desktop's account, its home, the guest's name, and nothing left of the way
#    they were called before 1.0.0. A system from before the rename keeps its files while the names change: the account
#    keeps uid 1000, /home/xdesk stays as a symlink to /home/xdesx (so absolute paths an app wrote resolve), and the old
#    repository, key and profile.d file are gone.
if [ "$guest" = 1 ]; then
    if getent passwd 1000 | grep -q '^xdesx:'; then pass "j) the desktop's account is xdesx (uid 1000)"
    else fail "j) uid 1000 is $(getent passwd 1000 | cut -d: -f1): the migration did not run (xdesx-update, xdesx-core 38)"; fi
    getent passwd xdesk >/dev/null 2>&1 && fail "j) a user xdesk is still there beside xdesx: two names, one home"
    if [ -L /home/xdesk ] && [ "$(readlink /home/xdesk)" = xdesx ]; then
        pass "j) /home/xdesk is a symlink to /home/xdesx: the paths apps wrote before the rename resolve"
    else
        fail "j) /home/xdesk is not a symlink to xdesx: absolute paths from before 1.0.0 do not resolve"
    fi
    if [ -d /home/xdesx ] && [ "${HOME:-}" = /home/xdesx ]; then pass "j) the home is /home/xdesx (\$HOME)"
    else note "j) the home is ${HOME:-none}, not /home/xdesx (this shell was started with another HOME)"; fi
    if [ "$(head -n 1 /etc/hostname 2>/dev/null)" = xdesx ]; then pass "j) /etc/hostname says xdesx"
    else fail "j) /etc/hostname says $(head -n 1 /etc/hostname 2>/dev/null): the guest's name is not xdesx"; fi
    old=$(ls /etc/profile.d/xdesk-pulse.sh /etc/apt/sources.list.d/xdesk.sources /usr/share/keyrings/xdesk-archive.asc 2>/dev/null | tr '\n' ' ')
    if [ -z "$old" ]; then pass "j) nothing of the old name is left in /etc (repository, key, profile.d)"
    else fail "j) the old name is still in /etc: $old"; fi
    if dpkg-query -W xdesk-core >/dev/null 2>&1; then fail "j) xdesk-core is installed beside xdesx-core"
    else pass "j) the system package is xdesx-core"; fi
fi

echo
if [ "$failures" -gt 0 ]; then
    echo "${red}$failures FAIL${plain}, $notes NOTE — the 1.0 bar is not met."
    exit 1
fi
echo "${green}PASS${plain} — $notes NOTE."
exit 0
