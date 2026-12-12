#!/bin/sh
# Round 140, in the desktop's own terminal (a vendor session: Settings -> Linux -> Linux graphics driver "高通原厂").
#
# The one thing SSH cannot answer: whether mpv, with a real X window, decodes in hardware on the round's Mesa.  It runs
# the exact command linux/check/display-check.sh g) runs, with ~/cbt/r140/mesa in front of the system's Mesa through
# environment variables - nothing is installed, and unsetting them puts the system build back.
#
#   sh ~/cbt/r140/desk.sh            # the round's Mesa (xdesk23)
#   sh ~/cbt/r140/desk.sh system     # the installed one (xdesk22), the same command: the A/B
#
# Every run writes its log to ~/cbt/r140/ and prints PASS/FAIL per step; the picture is the owner's to confirm.
#
# On the phone this is ~/cbt/r140/desk.sh; the SSH half is ~/cbt/r140/run.sh (mpv-import-run.sh here).
set -u
home=$HOME/cbt/r140
mesa=$home/mesa
lib=$mesa/usr/lib/aarch64-linux-gnu
clip=${XDESK_CLIP:-$HOME/cbt/v.mp4}
which=${1:-r140}
fails=0

case $which in
    r140)
        export LD_LIBRARY_PATH=$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
        export LIBGL_DRIVERS_PATH=$lib/dri
        export LIBVA_DRIVERS_PATH=$lib/dri
        ;;
    system) ;;
    *) echo "usage: desk.sh [r140|system]" >&2; exit 2 ;;
esac
export XDESK_AHB_DEBUG=${XDESK_AHB_DEBUG:-1}

say() { echo; echo "== $* =="; }
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; fails=$((fails + 1)); }

say "session"
echo "DISPLAY=${DISPLAY:-} driver=XDESK_VENDOR_VULKAN=${XDESK_VENDOR_VULKAN:-} HYBRIS_LINKER_DIR=${HYBRIS_LINKER_DIR:-}"
echo "XDESK_AHB_WSI=${XDESK_AHB_WSI:-} XDESK_VA_AHB=${XDESK_VA_AHB:-} build=$which"
[ -r "$clip" ] || { fail "no $clip (all.sh installs it: ~/cbt/v.mp4)"; exit 1; }

say "the driver this terminal got"
if command -v glxinfo >/dev/null 2>&1; then
    glxinfo -B 2>/dev/null | grep -E "OpenGL (version|renderer) string" | sed 's/^/    /'
    glxinfo -B 2>/dev/null | grep -q "Mesa 27.0.0-devel" && pass "glxinfo: the devel Mesa (xdesk23 if \$build=r140)" \
        || echo "NOTE glxinfo: not the devel Mesa - check LD_LIBRARY_PATH and LIBGL_DRIVERS_PATH"
else
    echo "NOTE no glxinfo (sudo apt install mesa-utils-extra)"
fi

say "mpv-import-probe: what mpv's interop does, without a window"
"$home/mpv-import-probe" > "$home/desk-probe-$which.out" 2>&1
rc=$?
grep -E "^> (plane|PASS|FAIL|RESULT)|tva: AHardwareBuffer NV12|tva: NV12 as two" "$home/desk-probe-$which.out" | sed 's/^/    /'
[ $rc -eq 0 ] && pass "the probe: every plane imported" || fail "the probe (exit $rc)"

say "mpv, the display-check g) command, 8 s"
timeout 90 mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8 \
    --msg-level=all=v "$clip" > "$home/desk-mpv-$which.log" 2>&1
status=$?
if [ $status -eq 139 ] || [ $status -eq 134 ]; then
    fail "mpv crashed (status $status) on the decoded frame's import"
elif grep -qi 'using hardware decoding (vaapi)' "$home/desk-mpv-$which.log"; then
    pass "$(grep -i 'using hardware decoding' "$home/desk-mpv-$which.log" | head -1 | sed 's/^\[[^]]*\] *//')"
    grep -qiE 'using software decoding|falling back' "$home/desk-mpv-$which.log" &&
        fail "mpv fell back to software"
    grep -q 'VO: ' "$home/desk-mpv-$which.log" && echo "    $(grep -m1 'VO: ' "$home/desk-mpv-$which.log")"
    grep -q 'Using EGL dmabuf interop via GL_EXT_EGL_image_storage' "$home/desk-mpv-$which.log" &&
        echo "    $(grep -m1 'Using EGL dmabuf interop' "$home/desk-mpv-$which.log")"
    grep -c 'mapping VAAPI EGL image failed' "$home/desk-mpv-$which.log" | grep -qx 0 &&
        pass "no 'mapping VAAPI EGL image failed'" || fail "'mapping VAAPI EGL image failed' in the log"
    n=$(grep -c 'xdesk-ahb: register' "$home/desk-mpv-$which.log" 2>/dev/null || true)
    echo "    AHardwareBuffer registrations in mpv's process: ${n:-0} (two per surface)"
else
    fail "mpv did not decode in hardware (status $status)"
    grep -E '\[vo/gpu|\[vd\]' "$home/desk-mpv-$which.log" | tail -8 | sed 's/^/    /'
fi

say "MANUAL"
echo "the picture: the clip plays and the colours are right (the owner's answer, not this script's)"
echo "log: $home/desk-mpv-$which.log"

say "RESULT"
[ $fails -eq 0 ] && echo "PASS $which" || echo "FAIL $which ($fails)"
exit $fails
