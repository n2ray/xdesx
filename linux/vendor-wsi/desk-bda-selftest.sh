#!/bin/bash
# Offline regression test for desk-bda.sh: bda-probe, the wine launcher and
# timeout are faked inside a throwaway tree, so no Vulkan driver, GPU or Wine
# install is needed and no real probe ever runs.
set -eu
src=$(dirname "$0")/desk-bda.sh
fails=0
ok()    { printf 'ok   %s\n' "$1"; }
bad()   { printf 'FAIL %s\n' "$1"; fails=$((fails + 1)); }
check() { [ "$2" = "$3" ] && ok "$1" || bad "$1: want [$2] got [$3]"; }

work=$(mktemp -d "${TMPDIR:-/tmp}/bda-selftest.XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
fx=$work/fx; bin=$work/bin
mkdir -p "$fx" "$bin" "$work/gpu/placed" || exit 1

# Fixture: copy the script under test, rewriting only its launcher path.
launcher=$bin/xdesx-wine-vulkan
sed 's|^launcher=/usr/local/bin/xdesx-wine-vulkan$|launcher="$FAKE_LAUNCHER"|' "$src" >"$fx/desk-bda.sh"
grep -Fqx 'launcher="$FAKE_LAUNCHER"' "$fx/desk-bda.sh" || exit 1
export FAKE_LAUNCHER=$launcher

cat >"$launcher" <<'LAUNCHER'
#!/bin/bash
printf '%s\n' "$*" >>"$FAKE_LAUNCH_LOG"   # record every placed call
exec "$@"
LAUNCHER
cat >"$bin/timeout" <<'TIMEOUT'
#!/bin/bash
shift 3             # drop "-k 5 60"; no dependency on a real timeout(1)
exec "$@"
TIMEOUT

cat >"$fx/bda-probe" <<'PROBE'
#!/bin/bash
# fake probe: layer mode type; behaviour chosen by FAKE_* variables
layer=$1 mode=$2 type=$3
[ "$layer" = placed ] || [ "${FAKE_ACTIVE_ANY:-0}" = 1 ] &&
    echo "DD_PLACED device active backend=android-blob"
[ "${FAKE_VERIFIED:-1}" = 1 ] && echo "VERIFIED $mode on $layer"
case ${FAKE_BLOB:-ok} in
    ok)      echo "DD_PLACED blob size=1048576 type=$type"; echo "target bound" ;;
    nobound) echo "DD_PLACED blob size=1048576 type=$type" ;;
    missing) echo "target bound" ;;
    wrong)   echo "DD_PLACED blob size=1048576 type=2"; echo "target bound" ;;
    after)   echo "target bound"; echo "DD_PLACED blob size=1048576 type=$type" ;;
esac
[ "${FAKE_RC_ROW:-}" = "$layer/$mode/$type" ] && exit 4
exit "${FAKE_RC:-0}"
PROBE
chmod +x "$launcher" "$bin/timeout" "$fx/bda-probe"

: >"$work/gpu/vendor.json"; : >"$work/gpu/placed/xdesx-wine-placed.json"
export PATH=$bin:$PATH FAKE_LAUNCH_LOG=$work/launch.log
export XDESK_GPU_DIR=$work/gpu VK_DRIVER_FILES=$work/gpu/vendor.json

run() {     # $1 label; sets st (exit status) and summ (summary path)
    rm -rf "$fx"/bda-results.*
    : >"$FAKE_LAUNCH_LOG"
    st=0
    bash "$fx/desk-bda.sh" >"$work/$1.log" 2>&1 || st=$?
    set -- "$fx"/bda-results.*/summary
    summ=$1
    test -f "$summ" || { cat "$work"/*.log >&2; exit 1; }
}
scenario() {    # label want_exit want_alive want_notapplied want_rows
    run "$1"
    check "$1: exit status" "$2" "$st"
    check "$1: ALIVE rows" "$3" "$(grep -c ' ALIVE (exit ' "$summ")"
    check "$1: NOTAPPLIED rows" "$4" "$(grep -c ' NOTAPPLIED (exit ' "$summ")"
    if [ "$#" = 6 ]; then check "$1: $6 rows" "$5" "$(grep -c " $6 (exit " "$summ")"; fi
    check "$1: total rows" "$5" "$(grep -c ' (exit [0-9][0-9]*)$' "$summ")"
}

# Vendor session: 2 compatible types per layer x 2 layers x 3 modes = 12 rows.
export XDESK_VENDOR_VULKAN=1
scenario "vendor-ok" 0 12 0 12
check "vendor-ok: launcher calls" 6 "$(grep -c '' "$FAKE_LAUNCH_LOG")"
for t in 0 6; do check "native type $t" 3 "$(grep -c "^direct .*type=$t " "$summ")"; done
for t in 1 4; do check "import type $t" 3 "$(grep -c "^placed .*type=$t " "$summ")"; done
export FAKE_ACTIVE_ANY=1; scenario "direct-sees-placed" 2 6 6 12; unset FAKE_ACTIVE_ANY
export FAKE_BLOB=nobound; scenario "target-marker-missing" 2 6 6 12; unset FAKE_BLOB
export FAKE_BLOB=missing; scenario "blob-missing" 2 6 6 12; unset FAKE_BLOB
export FAKE_BLOB=wrong;   scenario "blob-wrong-type" 2 6 6 12; unset FAKE_BLOB
export FAKE_BLOB=after;   scenario "blob-after-target" 2 6 6 12; unset FAKE_BLOB
export FAKE_RC=4;         scenario "probe-lost" 1 0 0 12 LOST; unset FAKE_RC
export FAKE_RC=3;         scenario "probe-mismatch" 1 0 0 12 MISMATCH; unset FAKE_RC
export FAKE_RC=124;       scenario "probe-timeout" 1 0 0 12 TIMEOUT; unset FAKE_RC
export FAKE_VERIFIED=0;   scenario "probe-unverified" 2 0 12 12; unset FAKE_VERIFIED
export FAKE_BLOB=missing FAKE_RC_ROW=placed/ssbo/4
scenario "lost-beats-notapplied" 1 6 5 12
check "lost-beats-notapplied: LOST rows" 1 "$(grep -c ' LOST (exit ' "$summ")"
unset FAKE_BLOB FAKE_RC_ROW

# Control only: no vendor session, direct layer only, 3 rows, exit 0.
unset XDESK_VENDOR_VULKAN VK_DRIVER_FILES
scenario "control-only" 0 3 0 3
check "control-only: banner" 1 "$(grep -c '^Control only' "$summ")"

if [ "$fails" -ne 0 ]; then printf '\n%d check(s) failed\n' "$fails"; exit 1; fi
echo "all checks passed"
