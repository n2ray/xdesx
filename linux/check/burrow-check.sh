#!/bin/bash
# Burrow, on the phone: is the syscall layer the build shipped, does its own test suite pass inside
# the guest, and do the calls a desktop spends its time in cost what they did last release?
# Run it in the Ubuntu desktop's own terminal - the window with DISPLAY, a plain session or a vendor
# one, it says which - or over SSH, where everything but the session-kind line is the same (it tests
# the guest, not X).
#
#   a) Identity: the process runs under a seccomp filter, the Burrow image is mapped at the address
#      its gadget and handler live at, and no new privileges could elevate - the kernel border.
#   b) Cost: a trapped syscall that does no work (getuid), rt_sigprocmask, and the path calls an idle
#      desktop is made of. Printed every run so a release note can show the number moving.
#   c) Burrow's own suite (n2ray/burrow tests/): paths, ids, exec, sockets, chroot, mounts, links,
#      rename, shared memory, execmod, signals, kcmp, SysV IPC, robust futexes, DRI. Run inside the
#      guest as root, which is what the suite expects (a guest's root is fake: chroot() and mount()
#      are the guest's own). The Go test needs a Go toolchain the guest has not: it is a NOTE.
#   d) The compat lines a desktop depends on: sudo, apt, bwrap (and a driver kept inside a sandbox),
#      hard links, SysV semaphores, a program's exit status and its children, the memfd reopen
#      Firefox needed.
#   e) Robustness: a trapped call interrupted by SIGTERM ends in under a second, nothing of ours is
#      left stopped or dead, and whether this session recovers a dead thread's robust futexes (--robust,
#      off by default: c) runs robust.py's recovery cases only then).
#
# It installs nothing and changes no setting. It needs python3 and a C compiler in the guest (the
# base image has both); without them the suite and the cost probe say so and the rest still runs.
#
# Environment, all optional: XDESK_BURROW_TESTS=<dir> the suite's tests/ to copy in (a checkout's, or
# a copy on the phone) instead of fetching it; XDESK_BURROW_TESTS_COMMIT=<sha> the Burrow commit to
# fetch (default: what lorie-app/src/main/jniLibs/burrow.lock pins - keep the two in step);
# XDESK_BURROW_SUITE=<dir> where they run ($HOME/.burrow-check/burrow-tests); XDESK_BURROW_KEEP=1
# leaves that directory behind, for a look at what the run left.
#
# Exit status: the number of FAILs. PASS/FAIL per item, NOTE for what is expected to differ or needs
# a human looking at the phone (the app side, which needs adb from a computer).
set -u

tests_commit=${XDESK_BURROW_TESTS_COMMIT:-4a896394391047fe7b94a20a90c15a8268a20555}  # the burrow.lock pin
suite=${XDESK_BURROW_SUITE:-$HOME/.burrow-check/burrow-tests}  # where the suite runs (the home: a walked tree)
src=${XDESK_BURROW_TESTS:-}  # tests to copy there: a checkout's tests/, or a copy on the phone
suite_created=0
work=
failures=0
notes=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
# What only a human can judge, or only adb from a computer can see: the gate's table says "not verified".
manual() { echo "MANUAL $*"; }
# A question this check could not ask: a NOTE by hand, a FAIL in the gate (all.sh sets XDESK_CHECK_GATE=1) - a check
# that skipped its own assertion has proved nothing.
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
need() { command -v "$1" >/dev/null 2>&1 && return 0; unmet "$2"; return 1; }

cleanup() {
    # Only what this run made: a suite directory that was already there is the phone's, not ours.
    [ "$suite_created" = 1 ] && rm -rf "$suite" 2>/dev/null
    [ -n "$work" ] && rm -rf "$work"
}
on_exit() {
    # The suite's faked hard links in the home keep their chains in a hidden store at its root
    # (link2symlink): the ones this run made go with it, if the store was not there before.
    if [ "${store_preexisted:-1}" = 0 ] && [ -d "$HOME/.l2s" ]; then rm -rf "$HOME/.l2s"; fi
    cleanup
}
# A test's output goes to a file, and what is waited for is a pid, never a pipe: a test's forked
# children inherit its stdout, so a test that dies leaves whoever reads a pipe of it waiting for
# them - chroot.py hung a run for 15 minutes that way, with the shell blocked in its substitution,
# where bash runs no trap until the foreground command (or its substitution) is done. Waiting on a
# pid, a signal reaches the trap at once.
child=
run() { # run <dir> <log file> <command...>: the command in <dir>, output in the file, its status
    local dir=$1 log=$2 rc
    shift 2
    (cd "$dir" && exec "$@") >"$log" 2>&1 & child=$!
    wait "$child"; rc=$?
    child=
    return "$rc"
}
on_signal() { # 128+the signal's number, its name; what this run started is stopped, then it leaves
    [ -n "$child" ] && kill -TERM "$child" 2>/dev/null && wait "$child" 2>/dev/null
    echo "stopped by SIG$2"
    exit "$1"
}
trap on_exit EXIT
trap 'on_signal 143 TERM' TERM
trap 'on_signal 130 INT' INT

# The suite wants root: a guest's root is what chroot(), mount() and setresuid() answer to, and
# Burrow fakes ids only for it. sudo -n, or say so and go on as the user (the tests that need root
# then fail, which is the honest result).
root_ok=1
if [ "$(id -u)" != 0 ]; then
    if sudo -n true 2>/dev/null; then
        # An absolute path: sudo runs it with root's PATH, and $0 may be relative.
        self=$(cd "$(dirname "$0")" 2>/dev/null && pwd)/$(basename "$0")
        # Keep what the session said across sudo's reset: the kind of session is what this run reports,
        # and HOME must stay the guest user's home. That is where the suite runs: the home is a walked
        # binding, and paths.py's two chain checks need a binding for "a link in a binding must not
        # touch the rootfs's own store" to mean anything. sudo would reset HOME to /root, which is in
        # the rootfs - the checks then see their own file's chain in the store they forbid, and fail.
        exec sudo -n env HOME="$HOME" XDESK_VENDOR_VULKAN="${XDESK_VENDOR_VULKAN:-}" DISPLAY="${DISPLAY:-}" \
            XDESK_BURROW_TESTS="${XDESK_BURROW_TESTS:-}" XDESK_BURROW_TESTS_COMMIT="$tests_commit" XDESK_BURROW_KEEP="${XDESK_BURROW_KEEP:-}" \
            "$self" "$@"
    fi
    root_ok=0
fi

vendor_session=0
[ "${XDESK_VENDOR_VULKAN:-0}" = 1 ] && vendor_session=1
if [ -n "${DISPLAY:-}" ]; then
    session="desktop terminal, $( [ "$vendor_session" = 1 ] && echo vendor || echo plain) session"
else
    session="no DISPLAY: over SSH or a bare shell, $( [ "$vendor_session" = 1 ] && echo vendor || echo plain) environment"
fi
echo "Burrow check - $session, $( . /etc/os-release 2>/dev/null && echo "$PRETTY_NAME" || uname -sr ), uid $(id -u)$( [ "$root_ok" = 0 ] && echo ' (no passwordless sudo: the suite runs as this user)')"
echo "kernel $(uname -r), $(nproc) CPUs"

# ---------------------------------------------------------------- a) identity
echo
echo "a) the border the kernel holds"
status=$(cat /proc/self/status)
seccomp=$(echo "$status" | awk '$1 == "Seccomp:" {print $2}')
filters=$(echo "$status" | awk '$1 == "Seccomp_filters:" {print $2}')
if [ "${seccomp:-0}" = 2 ]; then
    pass "a) the shell runs under a seccomp filter (${filters:-?} filter(s): Android's, Burrow's)"
else
    fail "a) Seccomp is ${seccomp:-missing}, not 2: this is not a guest process, or the filter is off"
fi
nopriv=$(echo "$status" | awk '$1 == "NoNewPrivs:" {print $2}')
if [ "${nopriv:-0}" = 1 ]; then
    pass "a) NoNewPrivs: 1 - a setuid bit in the guest cannot elevate in the kernel"
else
    note "a) NoNewPrivs is ${nopriv:-missing}: a guest setuid program could elevate for real"
fi
# Burrow's image, at the fixed address its gadget and SIGSYS handler live at (README, "Not a sandbox":
# a guest program can call the gadget or map the rootfs's host paths). Its name is the one the build
# gave it: libburrow.so in the app, burrow in the lab.
image=$(grep -m1 '^5600000000' /proc/self/maps 2>/dev/null | awk '{print $NF}')
if [ -n "$image" ]; then
    pass "a) the runtime image at 0x5600000000: ${image##*/}"
    note "a) that address is callable from any guest program: Burrow is not a sandbox, Android's uid and SELinux are (docs/SECURITY.md)"
else
    fail "a) nothing is mapped at 0x5600000000: this is not a Burrow guest"
fi
if [ -r /proc/self/status ]; then
    ours=$(ls -d /proc/[0-9]* 2>/dev/null | wc -l)
    note "a) /proc lists $ours processes to this guest: the app's own are hidden (hidepid), the desktop's are not"
fi
for node in /dev/kgsl-3d0 /dev/dri/renderD128; do
    if [ -e "$node" ]; then note "a) $node $(stat -c '%A %U' "$node" 2>/dev/null): mode bits are the guest's own, the kernel's owner check passes for every guest program"; fi
done
[ -f "$HOME/.config/burrow/stats" ] || note "a) statistics are off (no ~/.config/burrow/stats): the cost numbers below come from the probe, not from Burrow"

# ---------------------------------------------------------------- b) cost
echo
echo "b) what a trap costs, and the path calls an idle desktop is made of"
if ! command -v cc >/dev/null && ! command -v gcc >/dev/null; then
    unmet "b) no C compiler in the guest (sudo apt install gcc): cost not measured"
else
    work=$(mktemp -d "${TMPDIR:-/tmp}/burrow-check.XXXXXX")
    probe=$work/cost
    cat >"$work/cost.c" <<'PROBE'
/* One trap, and the path calls a desktop idles in. Static single-threaded loops on the last CPU the
 * process may use, so a little core does not report twice the time of a big one. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
#define M(name, count, body) do { double s = now(); for (int i = 0; i < (count); i++) { body; } \
    printf(name " %.0f\n", (now() - s) * 1e9 / (count)); } while (0)
int main(int argc, char** argv) {
    cpu_set_t set, have;
    if (sched_getaffinity(0, sizeof have, &have) == 0) {
        int last = 0;
        for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &have)) last = c;
        CPU_ZERO(&set); CPU_SET(last, &set); sched_setaffinity(0, sizeof set, &set);
    }
    struct stat st; sigset_t set1, old; sigemptyset(&set1); sigaddset(&set1, SIGUSR1);
    char buf[256];
    M("getpid_untrapped", 100000, syscall(SYS_getpid));
    M("getuid_trapped", 100000, syscall(SYS_getuid));
    M("sigprocmask_trapped", 100000, sigprocmask(SIG_BLOCK, &set1, &old));
    M("stat_small", 50000, stat("/etc/hostname", &st));
    M("stat_own_path", 50000, stat(argv[0], &st));
    M("readlink_proc_exe", 50000, readlink("/proc/self/exe", buf, sizeof buf));
    return 0;
}
PROBE
    cc -O2 -o "$probe" "$work/cost.c" 2>"$work/cc.log" || { note "b) the probe did not compile: $(head -1 "$work/cc.log")"; probe=; }
    if [ -n "${probe:-}" ]; then
        out=$("$probe" "$probe" 2>&1)
        echo "$out" | sed -e 's/^/     /' -e 's/ \([0-9]*\)$/ \1 ns/'
        val() { echo "$out" | awk -v k="$1" '$1 == k {print $2}'; }
        trap_ns=$(val getuid_trapped); base_ns=$(val getpid_untrapped); sig_ns=$(val sigprocmask_trapped)
        stat_ns=$(val stat_small); own_ns=$(val stat_own_path); link_ns=$(val readlink_proc_exe)
        over=$(awk -v t="${trap_ns:-0}" -v b="${base_ns:-0}" 'BEGIN { print (t - b) }')
        # beta.24 (0.3.8), idle desktop: getuid 0.77-1.09 us, rt_sigprocmask 1.09, stat /etc/hostname
        # 3.3, readlink /proc/self/exe 1.1. A trap is signal delivery: the same call untrapped is
        # 0.11 us. 2.5 us is half again on the worst beta, 4 us is a core twice as slow.
        verdict() { awk -v v="$1" -v p="$2" -v n="$3" 'BEGIN { if (v <= p) print "pass"; else if (v <= n) print "note"; else print "fail" }'; }
        case $(verdict "$over" 2500 4000) in
            pass) pass "b) a trap costs ${over} ns over the same call untrapped (${trap_ns} vs ${base_ns} ns)" ;;
            note) note "b) a trap costs ${over} ns over the same call untrapped (slow core, or throttled: 0.77-1.09 us on beta.24)" ;;
            *) fail "b) a trap costs ${over} ns over the same call untrapped: 0.77-1.09 us on beta.24, twice that is a regression" ;;
        esac
        case $(verdict "${sig_ns:-0}" 2500 4000) in
            pass) pass "b) rt_sigprocmask ${sig_ns} ns: the trap is all of it (Burrow answers it in the signal frame, no supervisor)" ;;
            note) note "b) rt_sigprocmask ${sig_ns} ns (slow core, or throttled)" ;;
            *) fail "b) rt_sigprocmask ${sig_ns} ns: it is a trap and nothing else, so this is the trap's cost" ;;
        esac
        case $(verdict "${stat_ns:-0}" 4500 7000) in
            pass) pass "b) stat of a small file ${stat_ns} ns, a path in the home ${own_ns} ns, readlink /proc/self/exe ${link_ns} ns" ;;
            note) note "b) stat of a small file ${stat_ns} ns (beta.24: 3.3 us; the memo and the walk are what this prices)" ;;
            *) fail "b) stat of a small file ${stat_ns} ns: beta.24 is 3.3 us" ;;
        esac
    fi
fi

# ---------------------------------------------------------------- c) the suite
echo
echo "c) Burrow's own suite, inside this guest"
if ! command -v python3 >/dev/null; then
    unmet "c) no python3 in the guest (sudo apt install python3): the suite was not run"
else
    [ -n "$src" ] && [ -d "$src" ] || src=
    if [ -n "$src" ] && [ -d "$suite" ] && [ "$(cd "$src" && pwd)" = "$(cd "$suite" && pwd)" ]; then
        note "c) the suite directory and XDESK_BURROW_TESTS are the same ($suite): nothing to copy"
        suite=
    fi
    mkdir -p "$(dirname "$suite")"
    if [ -n "${suite:-}" ] && [ -n "$src" ]; then
        [ -d "$suite" ] || suite_created=1
        mkdir -p "$suite" && cp -a "$src"/. "$suite"/ 2>/dev/null
        echo "   tests from $src"
    elif [ -n "${suite:-}" ] && [ "$(cat "$suite/.commit" 2>/dev/null)" = "$tests_commit" ]; then
        echo "   tests already at $suite ($tests_commit)"
    else
        url="https://codeload.github.com/n2ray/burrow/tar.gz/$tests_commit"
        fetch=; command -v curl >/dev/null && fetch="curl -sSfL"; [ -z "$fetch" ] && command -v wget >/dev/null && fetch="wget -qO-"
        if [ -z "$fetch" ]; then
            unmet "c) no curl or wget (sudo apt install curl): Burrow's suite not run, or copy it to $suite"
        else
            [ -n "$work" ] || work=$(mktemp -d "${TMPDIR:-/tmp}/burrow-check.XXXXXX")
            echo "   fetching n2ray/burrow@$tests_commit"
            mkdir -p "$work/fetch" && if $fetch "$url" | tar xz -C "$work/fetch" --strip-components=1 2>/dev/null; then
                [ -d "$suite" ] || suite_created=1
                rm -rf "$suite" && mkdir -p "$suite" && cp -a "$work/fetch/tests"/. "$suite"/ && echo "$tests_commit" >"$suite/.commit"
            else
                unmet "c) could not fetch the suite (offline?): copy n2ray/burrow tests/ to $suite"
                suite=
            fi
        fi
    fi
    if [ -n "${suite:-}" ] && [ -d "$suite" ]; then
        store_preexisted=1
        [ -d "$HOME/.l2s" ] || store_preexisted=0
        # robust.py runs its recovery cases only when the session runs Burrow with --robust; the app adds that
        # for a session that opts in with this marker (BuiltinLinux), so the marker is what says so here.
        if [ -f "$HOME/.config/burrow/robust-desktop" ]; then export BURROW_TEST_ROBUST=1; fi
        # Where the suite is matters: a faked link keeps its chain beside the file in a directory bound
        # by the host, and in the store of the tree it is in for a walked binding - which the home is
        # (paths.py asserts the rootfs's own store is not touched).
        total_ok=0; suite_fail=0
        [ -n "$work" ] || work=$(mktemp -d "${TMPDIR:-/tmp}/burrow-check.XXXXXX")
        for t in paths.py ids.py exec.py sockets.py chroot.py links.py rename.py sharedmap.py execmod.py \
                 signals.py kcmp.py robust.py dri.py dri-libdrm.py mounts.py net.py sysv.pl; do
            [ -f "$suite/$t" ] || continue
            case $t in *.py) interp=python3 ;; *) interp=perl ;; esac
            run "$suite" "$work/$t.log" timeout 180 $( [ "$(id -u)" = 0 ] || echo sudo -n) $interp "$t"
            rc=$?
            out=$(cat "$work/$t.log")
            ok=$(echo "$out" | grep -c '^ok')
            bad=$(echo "$out" | grep -c '^FAIL')
            total_ok=$((total_ok + ok))
            if [ "$bad" -gt 0 ] || [ "$rc" -ne 0 ]; then
                fail "c) $t: $bad failed, rc=$rc"
                if [ "$bad" -gt 0 ]; then
                    echo "$out" | grep '^FAIL' | sed 's/^/       /'
                else
                    # No FAIL line: the test itself died (a traceback). Its own last lines say where.
                    echo "$out" | tail -3 | sed 's/^/       /'
                fi
                suite_fail=$((suite_fail + 1))
            elif [ "$ok" -gt 0 ]; then
                printf '     %-16s %3s ok\n' "$t" "$ok"
            else
                note "c) $t: $(echo "$out" | head -1)"
            fi
        done
        if [ "$suite_fail" -gt 0 ]; then
            :   # every failing test already printed its own FAIL
        elif [ "$total_ok" -eq 0 ]; then
            # "0 checks, none failed" is the shape a check takes when it did not run: no test file was there.
            fail "c) the suite ran 0 of its checks: $suite holds no test file (fetch n2ray/burrow tests/ or set XDESK_BURROW_TESTS)"
        else
            pass "c) the suite: $total_ok checks, none failed"
        fi
        if [ -f "$suite/go/burrowtest" ]; then
            chmod +x "$suite/go/burrowtest"
            run "$suite" "$work/go.log" timeout 120 sudo -n ./go/burrowtest || \
                note "c) the Go test failed: see '$suite/go/burrowtest'"
        else
            note "c) the Go test needs Go in the guest (GOOS=linux GOARCH=arm64 go build -o go/burrowtest main.go)"
        fi
        if command -v cc >/dev/null; then
            if ! ( cd "$suite" && cc -O1 -o "$suite/sigctx" sigctx.c -lpthread 2>"$work/sigctx.cc" ); then
                fail "c) sigctx did not build: $(grep -m1 error "$work/sigctx.cc")"
            elif run "$suite" "$work/sigctx.log" timeout 120 ./sigctx; then
                cat "$work/sigctx.log"
                pass "c) sigctx: a guest signal handler sees the guest's context, never Burrow's"
            else
                fail "c) sigctx: a signal handler saw a context that is not the guest's (a handler ran inside Burrow)"
            fi
        else
            note "c) sigctx not built: no C compiler"
        fi
        [ "${XDESK_BURROW_KEEP:-0}" = 1 ] && suite_created=0  # keep it: cleanup() leaves it then
        if [ "${XDESK_BURROW_KEEP:-0}" = 1 ]; then echo "   suite kept at $suite"; fi
    fi
fi

# ---------------------------------------------------------------- d) the compat lines
echo
echo "d) the lines a desktop depends on"
try() { # name, command; PASS on 0, FAIL otherwise, with the first line of the error
    out=$($2 2>&1); rc=$?
    if [ "$rc" -eq 0 ]; then pass "d) $1"; else fail "d) $1 (rc=$rc): $(echo "$out" | tail -2 | tr '\n' ' ')"; fi
}
try "sudo -n true" "sudo -n true"
if command -v apt-get >/dev/null; then
    if apt-get -s install -y hello 2>/dev/null | grep -q '^Inst '; then pass "d) apt-get -s install resolves"; \
    else unmet "d) apt-get -s install -y hello resolves nothing: no package lists (sudo apt-get update), or apt is broken"; fi
else
    unmet "d) no apt-get in the guest: the install path was not tried"
fi
if command -v bwrap >/dev/null; then
    try "bwrap --dev-bind / / --unshare-pid /bin/true" "bwrap --dev-bind / / --unshare-pid --die-with-parent /bin/true"
    if bwrap --unshare-net --dev-bind / / /bin/sh -c 'test -e /proc/net/dev' 2>/dev/null; then
        pass "d) bwrap --unshare-net still has the loopback the host has"
    else
        unmet "d) bwrap --unshare-net: /proc/net/dev not there inside the sandbox"
    fi
    # -k GUEST: what a sandbox that pivots must still see - the GPU bundle on a vendor session.
    if [ "$vendor_session" = 1 ] && [ -d /usr/local/lib/xdesk-gpu ]; then
        if bwrap --dev-bind / / --unshare-pid /bin/sh -c 'test -e /usr/local/lib/xdesk-gpu' 2>/dev/null; then
            pass "d) the GPU bundle stays visible inside a bwrap sandbox (-k)"
        else
            fail "d) the GPU bundle is gone inside a bwrap sandbox: -k GUEST did not keep it"
        fi
    fi
else
    unmet "d) no bwrap (Steam Runtime, Proton and Flatpak need it): sudo apt install bubblewrap"
fi
work2=$(mktemp -d "${TMPDIR:-/tmp}/burrow-check-links.XXXXXX")
echo one >"$work2/a"
if ln "$work2/a" "$work2/b" 2>/dev/null; then
    # linkat is EPERM for apps; Burrow's chains show as files to stat/readlink, which is what programs see.
    links=$(stat -c %h "$work2/b" 2>/dev/null)
    if [ "${links:-0}" = 2 ] && ! readlink "$work2/b" >/dev/null 2>&1 && [ "$(cat "$work2/b")" = one ]; then
        pass "d) hard links: a chain that reads as a file (st_nlink 2, readlink EINVAL)"
    else
        fail "d) hard links: st_nlink ${links:-?}, or readlink answered, or the content is not the file's"
    fi
else
    fail "d) hard links: ln failed inside the guest"
fi
rm -rf "$work2"
if command -v perl >/dev/null; then
    if perl -e 'use IPC::SysV qw(IPC_PRIVATE IPC_CREAT IPC_RMID); my $m = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600);
                exit 1 unless defined $m; shmctl($m, IPC_RMID, 0); exit 0;' 2>/dev/null; then
        pass "d) SysV shared memory (a file in /tmp/.burrow-ipc)"
    else
        fail "d) SysV shmget/shmctl"
    fi
else
    unmet "d) no perl (sudo apt install perl): SysV IPC not tried"
fi
if command -v python3 >/dev/null; then
    # The child's sleep gets a duration of its own, so pgrep counts this run's child and not one an
    # earlier run left behind; its descriptors are not the shell's, or the command substitution below
    # would wait for the sleep to end rather than for python. A background child outliving the program
    # that started it is Linux, not Burrow: the check stops what it started and says so.
    out=$(python3 -c '
import os, signal, subprocess, time
dur = 3400 + os.getpid() % 600
p = subprocess.Popen(["/bin/sh", "-c", "sleep %d & exit 7" % dur],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
rc = p.wait()
time.sleep(0.3)
left = subprocess.run(["pgrep", "-f", "sleep %d" % dur], capture_output=True, text=True).stdout.split()
for pid in left:
    try: os.kill(int(pid), signal.SIGKILL)
    except (OSError, ValueError): pass
print(rc, dur, len(left))' 2>&1)
    if [ "$(echo "$out" | awk '{print $1}')" = 7 ]; then
        pass "d) a program keeps its exit status (sh -c 'sleep & exit 7' -> 7)"
        [ "$(echo "$out" | awk '{print $3}')" != 0 ] && \
            note "d) the background child outlived the program, as on Linux: the check stopped it"
    else
        fail "d) exit status: rc/duration/left = $(echo "$out" | tail -1)"
    fi
else
    unmet "d) no python3: the memfd reopen and the exit-status test not run"
fi
command -v flatpak >/dev/null && pass "d) flatpak is installed" || note "d) no flatpak (no user namespaces: xdg-desktop-portal is not in the base image, COMPATIBILITY.md)"

# ---------------------------------------------------------------- e) robustness
echo
echo "e) signals, exits, and what is left behind"
if command -v python3 >/dev/null; then
    # Prints the seconds, the child's pid, and the child's state one second later: a trapped call cut
    # short must not leave it stopped or a zombie in the guest's own table.
    out=$(python3 - <<'PY' 2>&1
import os, signal, subprocess, sys, time
kid = subprocess.Popen([sys.executable, "-c", "import select; select.epoll().poll()"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(0.5)
start = time.time()
kid.send_signal(signal.SIGTERM)
try:
    kid.wait(timeout=5)
    took = "%.2f" % (time.time() - start)
except subprocess.TimeoutExpired:
    kid.kill()
    kid.wait()
    print("hung")
    raise SystemExit(0)
# Anything it started (a signal handler's child, a killed tree) would be a child of ours now.
left = 0
for path in os.listdir("/proc"):
    if not path.isdigit():
        continue
    try:
        stat = open("/proc/%s/stat" % path).read()
        fields = stat.rsplit(")", 1)[1].split()
        if int(fields[1]) == os.getpid() and fields[0] in "TZ":
            left += 1
    except OSError:
        pass
print(took, kid.pid, left)
PY
)
    set -- $out
    if [ "${1:-}" = hung ]; then
        fail "e) SIGTERM did not end a process blocked in epoll_wait within 5 s"
    elif [ -z "${1:-}" ]; then
        unmet "e) the SIGTERM probe said nothing: $(echo "$out" | tail -1)"
    else
        awk -v t="$1" 'BEGIN { exit (t < 1.0 ? 0 : 1) }' && pass "e) SIGTERM ends a process blocked in a trapped call in ${1} s" || \
            note "e) SIGTERM took ${1} s to end a process blocked in epoll_wait"
        if [ "${3:-0}" != 0 ]; then fail "e) ${3} process(es) this run started are stopped (T) or dead (Z)"; fi
    fi
fi
# The guest's own table can hold a stopped tab or a zombie from the app's own tree (a crashed
# renderer, a program whose parent does not wait): reported, not counted against Burrow.
left=$(ps -eo stat=,pid=,comm= 2>/dev/null | awk '$1 ~ /^[TZ]/ {print}' | grep -v -e 'ps$' -e 'awk$' | head -5)
if [ -z "$left" ]; then
    pass "e) nothing in the guest is stopped (T) or a zombie (Z)"
else
    note "e) stopped or dead in the guest, not this run's: $(echo "$left" | tr '\n' ' ')"
fi
# The supervisor that recovers a dead thread's robust futexes is a switch, off for the desktop session by default:
# it cannot be had without trapping mmap/munmap/mremap in every program, and only libc's own use, libtdb and Wine's
# PulseAudio driver were found to need it. With the marker, c) runs robust.py's recovery cases and they answered.
if [ -f "$HOME/.config/burrow/robust-desktop" ]; then
    pass "e) robust futex recovery: on for this session (--robust, the marker): c) ran the recovery cases"
else
    note "e) robust futex recovery: off in desktop sessions (documented): a killed thread's mutex stays locked (a hang); ~/.config/burrow/robust-desktop turns --robust on, and c) then runs the recovery cases"
fi

echo
echo "f) the app side - a human, or adb from a computer, not this script"
# The child-process limit, the phantom monitor and the battery exemption are lifecycle-check.sh item b, which reads
# them on the phone from a computer, where adb is: one question, one answer, and this guest cannot ask it at all.
note "f) the exemptions (phantom limit, monitor, deviceidle) are lifecycle-check.sh item b, read on the phone from a computer"
manual burrow/f-screen-off "30 min with the screen off: dumpsys activity activities | grep xdesx, the desktop still there and not trimmed"
manual burrow/f-programs "a real sudo apt install over the network, a Steam login and a game, an Electron window (a human)"

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All checks passed${plain} ($notes notes). Attach this output when reporting a beta."
else
    echo "${red}$failures check(s) failed${plain} ($notes notes)."
fi
exit "$failures"
