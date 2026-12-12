#!/bin/sh
# Round 140, on the phone, over SSH: the two measurements this round has without an X display.
#
#   mpv's EGL import of a decoded NV12 surface, with the round's Mesa unpacked in ~/cbt/r140/mesa (not installed)
#   - the shape mpv's hwdec=vaapi has, no window, no DRI3 - and, beside it, the same run on the system's Mesa and the
#   dma-heap control (XDESK_VA_AHB=0) that must still be refused.
#   The session's AHB registry one process apart (ahb-session-test, built from the series' own util/xdesk_ahb.c), which
#   is Firefox's route: it has to stay green while mpv's is repaired.
#
# Run it in an SSH shell of a vendor session (that shell has /system, HYBRIS_LINKER_DIR and LIBVA_DRIVER_NAME=termuxva).
# It changes nothing: both trees are unpacked under ~/cbt/r140 and pointed at with environment variables.
#
# On the phone this is ~/cbt/r140/run.sh, beside mpv-import-probe.c and the unpacked tarball (~/cbt/r140/mesa); the
# desktop's half is ~/cbt/r140/desk.sh (mpv-import-desk.sh here).
set -u
home=$HOME/cbt/r140
mesa=$home/mesa
lib=$mesa/usr/lib/aarch64-linux-gnu
probe=$home/mpv-import-probe
fails=0
round_ld=$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}

say() { echo; echo "== $* =="; }

if [ ! -x "$probe" ] && [ -r "$(dirname "$0")/mpv-import-probe.c" ]; then
    say "building the probe"
    gcc -O2 -Wall -Wextra -o "$probe" "$(dirname "$0")/mpv-import-probe.c" -lva -lva-drm -ldl || exit 2
fi

say "the trees"
ls -ld "$mesa" /usr/lib/aarch64-linux-gnu/libgallium-27.0.0-devel.so 2>&1
echo "system:  $(strings /usr/lib/aarch64-linux-gnu/libgallium-27.0.0-devel.so | grep -c '^XDESX_AHB_WSI$') x XDESX_AHB_WSI, $(strings /usr/lib/aarch64-linux-gnu/libgallium-27.0.0-devel.so | grep -c '^XDESK_AHB_WSI$') x XDESK_AHB_WSI"
echo "r140:    $(strings "$lib/libgallium-27.0.0-devel.so" | grep -c '^XDESX_AHB_WSI$') x XDESX_AHB_WSI, $(strings "$lib/libgallium-27.0.0-devel.so" | grep -c '^XDESK_AHB_WSI$') x XDESK_AHB_WSI, $(strings "$lib/libgallium-27.0.0-devel.so" | grep -c '^HYBRIS_LINKER_DIR$') x HYBRIS_LINKER_DIR"
echo "session: XDESK_AHB_WSI=${XDESK_AHB_WSI:-} HYBRIS_LINKER_DIR=${HYBRIS_LINKER_DIR:-} XDESK_VA_AHB=${XDESK_VA_AHB:-}"

run_probe() { # run_probe <label> <env...>
    label=$1
    shift
    say "probe: $label"
    env "$@" "$probe" > "$home/probe-$label.out" 2>&1
    rc=$?
    grep -E "^> (VA-API|EGL |GL_VERSION|GL_RENDERER|plane|PASS|FAIL|RESULT)|tva: AHardwareBuffer NV12|tva: NV12 as two|xdesk-ahb: (register|lookup)" \
        "$home/probe-$label.out" | sed 's/^/    /'
    echo "    exit=$rc"
    [ $rc -eq 0 ] || fails=$((fails + 1))
}

say "the system's Mesa (xdesk22, what beta.61 installed)"
run_probe xdesk22-system
run_probe xdesk22-ahb-forced XDESK_VA_AHB=1

say "the round's Mesa (xdesk23) - the route must work with nothing set"
run_probe xdesk23-system LD_LIBRARY_PATH="$round_ld" LIBGL_DRIVERS_PATH="$lib/dri" LIBVA_DRIVERS_PATH="$lib/dri"

say "the control: dma-heap planes are still refused (that is the A/B for the route, not a defect)"
run_probe xdesk23-dmaheap LD_LIBRARY_PATH="$round_ld" LIBGL_DRIVERS_PATH="$lib/dri" LIBVA_DRIVERS_PATH="$lib/dri" XDESK_VA_AHB=0

say "Firefox's route: one process apart, from the series' own src/util/xdesk_ahb.c"
if [ -x "$home/ahb-session-test" ]; then
    "$home/ahb-session-test" > "$home/ahb-session.out" 2>&1
    rc=$?
    grep -E "verdict|plane|import|register" "$home/ahb-session.out" | tail -6 | sed 's/^/    /'
    echo "    exit=$rc"
    [ $rc -eq 0 ] || fails=$((fails + 1))
else
    echo "NOTE ~/cbt/r140/ahb-session-test is not built: compile it from the series' own src/util/xdesk_ahb.c"
    echo "     (gcc -O2 -I MESA/src -I MESA/build/src -o ahb-session-test ahb-session-test.c MESA/src/util/xdesk_ahb.c \\"
    echo "          -l:libvulkan.so.1 -lpthread; round 102's build command is in ahb-session-test.c's header)"
fi

say "RESULT"
if [ $fails -eq 0 ]; then
    echo "PASS every measurement above: mpv's import on xdesk23, the dma-heap control refused, Firefox's registry"
else
    echo "FAIL $fails measurement(s) need reading (the logs are $home/probe-*.out, $home/ahb-session.out)"
fi
exit $fails
