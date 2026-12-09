#!/bin/bash
# One Mesa: the GPU stack of XDesk's built-in Ubuntu, in whichever kind of session this is run - a plain one (GL on
# Zink over Turnip) or a vendor one (Zink over the Qualcomm ICD). Run it in the desktop's terminal (the session's
# environment and the X display are part of what it measures) or over SSH for the checks that need no display.
#
# What it asserts, and why each one is a must-have for 1.0:
#
#   a) one Mesa: libva's two names in its own directory and the GL driver a client gets are one file. This is the
#      whole point of the round that removed the second build - a decoder and a renderer that can differ again are
#      the bug class (driconf read from the wrong prefix, a libgallium without GLES) that cost two rounds to find.
#   b) nothing of the old two-build layout is left: no Mesa in the APK's GPU bundle, no graphics/ on the library
#      path, no facade DSO.
#   c) OpenGL ES exists in that one libgallium: Firefox's glxtest creates an ES3 context before it asks EGL for the
#      render node, and a build without GLES leaves Firefox without a VA-API device.
#   d) the zink drirc entry is in effect: it is what keeps ANGLE off a path that miscompiles Skia's shaders and kills
#      Chrome's GPU process.
#   e) the renderer is the GPU's, not llvmpipe, in the session this runs in.
#   f) VA-API: libva finds the driver with nothing in its environment, and the node's own name is the one it asks for.
#   g) mpv decodes in hardware and stays alive (the frame's import, not the decoder, is what used to crash).
#   h) Firefox's EGL probe reaches the device and its VA-API test agrees - the round-29 fix, on whatever build is
#      installed.  glxtest answers in key/value pairs on separate lines, which is what this reads (a "KEY value" grep
#      finds the keys and never a value).
#   i) VLC: its VA-API converter derives an NV12 image before it decides anything, then imports one fd as two planes -
#      a shape a dma-buf-importing driver takes (a plain session).  On the vendor ICD, which imports AHardwareBuffers
#      only, no derived image can become a texture, so the bridge refuses the derive there before the client builds an
#      image it cannot have; VLC plays in software and this is a NOTE with the reason, not a FAIL.  The verdict comes
#      from VLC's own -vv log and its exit code - see i) below.
#
# It installs and changes nothing; it opens windows (mpv, VLC, Firefox-if-asked) and closes them again.
# Usage: display-check.sh [--with-firefox] [--with-vlc]   (both default to on when the programs and the clip exist)
set -u

clip=${XDESK_CLIP:-$HOME/cbt/v.mp4}
display=${DISPLAY:-}
work=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-display-check.XXXXXX")
pids=()
failures=0
with_firefox=1 with_vlc=1

for arg in "$@"; do
    case "$arg" in
        --with-firefox) with_firefox=1 ;;
        --without-firefox) with_firefox=0 ;;
        --with-vlc) with_vlc=1 ;;
        --without-vlc) with_vlc=0 ;;
        *) echo "usage: $0 [--with-firefox|--without-firefox] [--with-vlc|--without-vlc]" >&2; exit 2 ;;
    esac
done

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi
pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; }
evidence() { sed -e 's/^/     /' "$@"; }

cleanup() {
    local pid
    for pid in "${pids[@]:-}"; do [ -n "$pid" ] && kill "$pid" 2>/dev/null; done
    sleep 1
    for pid in "${pids[@]:-}"; do [ -n "$pid" ] && kill -KILL "$pid" 2>/dev/null; done
    for pid in $(pgrep -f 'xdesk-display-check\.' 2>/dev/null); do kill -KILL "$pid" 2>/dev/null; done
    rm -rf "$work"
}
trap cleanup EXIT INT TERM

L=/usr/lib/aarch64-linux-gnu
vendor_session=0
[ "${XDESX_VENDOR_VULKAN:-0}" = 1 ] && vendor_session=1
tarball_id=$(sed -n 's/^MESA_ID=//p' /usr/lib/xdesk/xdesk-gpu 2>/dev/null)
echo "XDesk display check - DISPLAY=${display:-(unset)}, session=$( [ "$vendor_session" -eq 1 ] && echo "vendor (XDESX_VENDOR_VULKAN=1)" || echo "plain" ), Mesa=${tarball_id:-<none>}"

driver_name() {
    case "$1" in
        "")                             echo "no GL renderer" ;;
        *QUALCOMM_PROPRIETARY*)         echo "vendor (Qualcomm proprietary)" ;;
        *MESA_TURNIP*)                  echo "Turnip" ;;
        *llvmpipe*|*softpipe*|*swrast*) echo "llvmpipe (software)" ;;
        *)                              echo "not named by the renderer" ;;
    esac
}

# glxtest answers with a key on one line and its value on the next (record_value() writes "KEY\nVALUE\n" in
# toolkit/xre/gfxtest/glxtest.cpp, for the GL probe and the VA-API one alike), so a run reads as "DRM_RENDERDEVICE"
# "/dev/dri/renderD128" and "VAAPI_SUPPORTED" "TRUE".  Read the pairs - by the names Firefox's own parser knows
# (widget/gtk/GfxInfo.cpp), because a value can be "EGL" or "TRUE" and a bare token would otherwise pass for a key.
# A "KEY=value" grep reads the keys and never a value (round 30's bug; round 33 found the same one in h)s VA-API test,
# where it made a passing test a FAIL with an empty reason).
gfxtest_pairs() {
    awk '
        BEGIN {
            n = split("VENDOR RENDERER VERSION TFP DRI_DRIVER DRM_RENDERDEVICE TEST_TYPE DDX_DRIVER " \
                      "MESA_VENDOR_ID MESA_DEVICE_ID MESA_ACCELERATED MESA_VRAM PCI_VENDOR_ID PCI_DEVICE_ID " \
                      "VAAPI_SUPPORTED VAAPI_HWCODECS VULKAN_SUPPORTED", names, " ")
            for (i = 1; i <= n; i++) key_name[names[i]] = 1
        }
        key_name[$1] && NF == 1 { if (key != "") print key "="; key = $1; next }
        key != ""               { print key "=" $0; key = "" }
    ' "$1"
}

# a) The one Mesa: libva's driver and the GL driver are one file.
echo
echo "a) one Mesa"
# The GL driver is what dri/zink_drv_video.so resolves to - the name Mesa's loader loads for zink, in either session -
# not the first libgallium-*.so in the directory: Ubuntu's own Mesa may still be beside the tarball's.
gl_driver=$(readlink -f "$L/dri/zink_drv_video.so" 2>/dev/null)
[ -e "$gl_driver" ] || gl_driver=$(ls -1 "$L"/libgallium-*.so 2>/dev/null | sort -V | tail -1)
if [ -z "$gl_driver" ] || [ ! -e "$gl_driver" ]; then
    fail "a) no libgallium in $L: the system Mesa (xdesk-gpu) is not installed"
else
    echo "   GL driver: $gl_driver"
    mesa_ok=1
    for name in termuxva_drv_video.so kgsl_drv_video.so; do
        if [ ! -L "$L/dri/$name" ]; then
            fail "a) $L/dri/$name is not a symlink into the system libgallium: $(ls -l "$L/dri/$name" 2>&1)"
            mesa_ok=0
        elif [ "$(readlink -f "$L/dri/$name")" != "$gl_driver" ]; then
            fail "a) $L/dri/$name -> $(readlink -f "$L/dri/$name"), not $gl_driver: a decoder and a GL driver that differ"
            mesa_ok=0
        fi
    done
    [ "$mesa_ok" -eq 1 ] && pass "a) libva's two names and the GL driver are one libgallium"
    # The GLES the one build must have (c) is compiled into that file; a build without it has no GLSL ES compiler.
    if grep -aq 'OpenGL ES GLSL ES' "$gl_driver" 2>/dev/null; then
        pass "a) the driver was built with OpenGL ES"
    else
        note "a) the driver carries no GLSL ES compiler: a build without -Dgles2?"
    fi
fi

# b) Nothing of the old two-build layout.
echo
echo "b) no second Mesa"
leftovers=""
for d in /usr/local/lib/xdesk-gpu/*/graphics /usr/local/lib/xdesk-gpu/*/video /usr/local/lib/xdesk-gpu/*/glx; do
    [ -e "$d" ] && leftovers="$leftovers $d"
done
[ -e /usr/lib/xdesk/hwvideo/va-facade.so ] && leftovers="$leftovers /usr/lib/xdesk/hwvideo/va-facade.so"
case ":${LD_LIBRARY_PATH:-}:" in
    *"/graphics/"*|*/graphics:*) leftovers="$leftovers LD_LIBRARY_PATH=$LD_LIBRARY_PATH" ;;
esac
if [ -n "$leftovers" ]; then
    fail "b) the old layout is still here:$leftovers"
else
    pass "b) the GPU bundle carries no Mesa, and nothing of the facade is left"
fi
if [ "$vendor_session" -eq 1 ]; then
    bundle=${XDESX_GPU_DIR:-}
    if [ -n "$bundle" ] && [ -e "$bundle/vendor.json" ]; then
        pass "b) the vendor session's bundle is the Vulkan runtime ($bundle)"
        for f in vendor.json xdesx-vendor-wsi.json deps; do
            [ -e "$bundle/$f" ] || note "b) $bundle/$f is missing: the vendor driver needs it"
        done
    else
        fail "b) a vendor session without an unpacked bundle (XDESX_GPU_DIR=${bundle:-unset})"
    fi
fi

# c) OpenGL ES, at run time: es2_info creates an ES2 context on the X display, eglCreateContext with ES3 is what
# Firefox's glxtest does, and a libgallium without the ES state tracker fails both.
echo
echo "c) OpenGL ES"
if [ -z "$display" ]; then
    note "c) no DISPLAY: skipped (run this in the desktop's terminal)"
elif command -v es2_info >/dev/null; then
    if timeout 20 es2_info >"$work/es2.log" 2>&1 && grep -qiE '^GL_RENDERER' "$work/es2.log"; then
        pass "c) $(grep -iE '^GL_RENDERER' "$work/es2.log" | head -1)"
        echo "   driver: $(driver_name "$(grep -iE '^GL_RENDERER' "$work/es2.log" | head -1)")"
    else
        fail "c) es2_info could not create an ES context (a libgallium without GLES):"
        evidence "$work/es2.log" | tail -5
    fi
else
    note "c) es2_info is missing: sudo apt install mesa-utils-extra"
fi

# d) The zink drirc entry, asked in Chrome's name so the answer does not depend on what this run drew.
echo
echo "d) the zink drirc entry (Chrome's GPU process)"
if [ -z "$display" ] || ! command -v glxinfo >/dev/null; then
    note "d) needs glxinfo and a display: sudo apt install mesa-utils"
elif [ ! -r /usr/share/drirc.d/00-zink-defaults.conf ]; then
    fail "d) /usr/share/drirc.d/00-zink-defaults.conf is missing (xdesk-core installs it)"
else
    vendor=$(MESA_DRICONF_EXECUTABLE_OVERRIDE=chrome timeout 20 glxinfo -B 2>/dev/null | sed -n 's/^OpenGL vendor string: //p' | head -1)
    case "$vendor" in
        *angleisbroken*) pass "d) Mesa reports \"$vendor\" to Chrome: the entry is in effect" ;;
        "")              note "d) glxinfo answered nothing on $display" ;;
        *)               fail "d) Mesa reports \"$vendor\" to Chrome, not the drirc entry's vendor: ANGLE can kill the GPU process" ;;
    esac
fi

# e) The renderer is the GPU's.
echo
echo "e) the renderer"
if [ -z "$display" ]; then
    note "e) no DISPLAY: skipped"
else
    renderer=""
    for program in "eglinfo -B -p x11" "glxinfo -B"; do
        command -v "${program%% *}" >/dev/null || continue
        # shellcheck disable=SC2086 # the program and its options above are meant to be split
        timeout 30 $program >"$work/egl.log" 2>&1 || continue
        renderer=$(grep -iE 'renderer' "$work/egl.log" | head -1)
        [ -n "$renderer" ] && break
    done
    if [ -z "$renderer" ]; then
        note "e) nothing answered: sudo apt install mesa-utils-extra"
    elif echo "$renderer" | grep -qiE 'llvmpipe|softpipe|swrast|software rasterizer'; then
        fail "e) the renderer is the CPU's: $renderer"
    else
        pass "e) $renderer"
        echo "   Vulkan driver: $(driver_name "$renderer")"
        if [ "$vendor_session" -eq 1 ] && echo "$renderer" | grep -q MESA_TURNIP; then
            note "e) a vendor session rendering on Turnip: XDESX_VENDOR_VULKAN is set but the ICD is not in effect"
        fi
        if [ "$vendor_session" -eq 0 ] && echo "$renderer" | grep -q QUALCOMM_PROPRIETARY; then
            note "e) a plain session rendering on the vendor driver: is XDESX_VENDOR_VULKAN in the environment?"
        fi
    fi
fi

# f) VA-API: the driver is found with nothing in libva's environment, and the node's own name is what libva asks for.
echo
echo "f) VA-API"
if ! command -v vainfo >/dev/null; then
    note "f) vainfo is missing: sudo apt install vainfo"
elif [ -z "$display" ]; then
    # libva picks a display of its own to probe and these fail without one; the same calls in the desktop's terminal are
    # what this asserts.
    note "f) no DISPLAY: skipped (run this in the desktop's terminal)"
else
    if ( unset LIBVA_DRIVER_NAME LIBVA_DRIVERS_PATH; timeout 30 vainfo >"$work/vainfo.log" 2>&1 ); then
        pass "f) vainfo answered with no LIBVA_* set ($(grep -c 'VAProfile' "$work/vainfo.log") profiles)"
        grep -m3 'VAProfile' "$work/vainfo.log" | evidence
    else
        fail "f) vainfo failed with nothing set:"
        evidence "$work/vainfo.log" | tail -5
    fi
    # The DRM path names the driver after the node (drmGetVersion says "kgsl" through xdesk-core's libdrm).
    if [ -e /dev/dri/renderD128 ]; then
        ( unset LIBVA_DRIVER_NAME LIBVA_DRIVERS_PATH
          timeout 30 vainfo --display drm --device /dev/dri/renderD128 >"$work/vainfo-drm.log" 2>&1 ) &&
            grep -q 'Trying to open .*kgsl_drv_video\.so' "$work/vainfo-drm.log" &&
            pass "f) the DRM path asks for kgsl_drv_video.so and gets a driver" ||
            note "f) the DRM path did not answer (vainfo --display drm --device /dev/dri/renderD128)"
    else
        note "f) /dev/dri/renderD128 is not there: is the container's GPU node bound?"
    fi
fi

# g) mpv: hardware decode, EGL window, and it must not die on the frame's import.
echo
echo "g) mpv, 8 s"
if ! command -v mpv >/dev/null; then
    note "g) mpv is missing: sudo apt install mpv"
elif [ -z "$display" ]; then
    note "g) no DISPLAY: skipped"
elif [ ! -r "$clip" ]; then
    note "g) no $clip (set XDESK_CLIP)"
else
    timeout 60 mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8 \
        --msg-level=vd=info,vo=info "$clip" >"$work/mpv.log" 2>&1
    status=$?
    if [ "$status" -eq 139 ] || [ "$status" -eq 134 ]; then
        fail "g) mpv crashed (status $status) on the decoded frame's import"
        evidence "$work/mpv.log" | tail -5
    elif grep -qi 'using hardware decoding (vaapi)' "$work/mpv.log"; then
        pass "g) $(grep -i 'using hardware decoding' "$work/mpv.log" | head -1)"
        if grep -qiE 'falling back|using software decoding' "$work/mpv.log"; then
            fail "g) ...and it fell back to software"
        fi
    else
        fail "g) mpv did not decode in hardware (status $status):"
        evidence "$work/mpv.log" | tail -10
    fi
fi

# h) Firefox: glxtest's EGL probe records the render node, and its VA-API test agrees (round 29's A).
echo
echo "h) Firefox's EGL probe"
gfxtest=""
for p in /usr/lib/firefox/gfxtest /opt/firefox/gfxtest /usr/lib/firefox-esr/gfxtest /usr/lib/firefox/glxtest; do
    [ -x "$p" ] && { gfxtest=$p; break; }
done
if [ "$with_firefox" -eq 0 ] || [ -z "$gfxtest" ]; then
    note "h) skipped: no gfxtest (only Firefox packages it) or --without-firefox"
elif [ -z "$display" ]; then
    note "h) no DISPLAY: skipped"
else
    DISPLAY="$display" MOZ_GFX_DEBUG=1 timeout 60 "$gfxtest" glx >"$work/ffglx.log" 2>&1
    pairs=$(gfxtest_pairs "$work/ffglx.log")
    echo "$pairs" | grep -E '^(TEST_TYPE|DRM_RENDERDEVICE|DRI_DRIVER|RENDERER)=' | head -6 | evidence
    test_type=$(echo "$pairs" | sed -n 's/^TEST_TYPE=//p' | head -1)
    node=$(echo "$pairs" | sed -n 's/^DRM_RENDERDEVICE=//p' | tail -1)
    if [ "$test_type" = EGL ] && [ -n "$node" ] && [ -e "$node" ]; then
        pass "h) the EGL probe reached the device ($node)"
        [ "$node" = /dev/dri/renderD128 ] ||
            note "h) Firefox renders on $node, not on the node the container presents (/dev/dri/renderD128)"
        # MOZ_GFX_DEBUG=1 for the reason on failure as well: vaapitest's own lines ("vaInitialize failed N", the
        # driver's error) are log(), not record_*(), so without it a failing run says nothing at all - a FAIL with
        # no reason after it, which is what this check printed before.
        DISPLAY="$display" MOZ_GFX_DEBUG=1 timeout 60 "$gfxtest" vaapi -d "$node" >"$work/ffva.log" 2>&1
        status=$?
        va_supported=$(gfxtest_pairs "$work/ffva.log" | sed -n 's/^VAAPI_SUPPORTED=//p' | head -1)
        if [ "$va_supported" = TRUE ]; then
            pass "h) Firefox's VA-API test: TRUE ($(gfxtest_pairs "$work/ffva.log" | sed -n 's/^VAAPI_HWCODECS=//p' | head -1) = the codecs it may decode)"
        else
            fail "h) Firefox's VA-API test did not pass on $node (exit $status, VAAPI_SUPPORTED=${va_supported:-none}):"
            evidence "$work/ffva.log"
        fi
    else
        fail "h) the EGL probe recorded no render node (the EGL display, the ES3 context or the device query failed):"
        echo "$pairs" | grep -E '^(TEST_TYPE|DRM_RENDERDEVICE|DRI_DRIVER|ERROR|WARNING)=' | head -8 | evidence
    fi
fi

# i) VLC: its own converter derives NV12 before it decides to use VA-API; refused, it decodes in software.
#    Asked with -vv, and its exit is read: at VLC's default verbosity only errors are printed, and every line that
#    says which step refused ("using glconv module", "Can't create Image KHR", zink's refusal) is a warning, an info
#    line or a driver's.  A run that fell back therefore leaves nothing behind to say why - round 30's plain session
#    left an empty log and a FAIL with no reason in it, which is a check that cannot be answered.
echo
echo "i) VLC, 8 s"
if [ "$with_vlc" -eq 0 ] || ! command -v vlc >/dev/null; then
    note "i) skipped: no vlc or --without-vlc"
elif [ -z "$display" ]; then
    note "i) no DISPLAY: skipped"
elif [ ! -r "$clip" ]; then
    note "i) no $clip (set XDESK_CLIP)"
else
    DMD_VA_LOG=1 timeout 90 vlc -vv --play-and-exit --run-time=8 "$clip" >"$work/vlc.log" 2>&1
    status=$?
    converter=$(grep -m1 -E 'using glconv module "glconv_vaapi_x11"' "$work/vlc.log")
    hwdecode=$(grep -m1 -iE 'Using .* for hardware decoding' "$work/vlc.log")
    derived=$(grep -m1 'derived image copy' "$work/vlc.log")
    # The one thing VLC's converter cannot work around, named by whoever refused: the driver's note (tva:, the vendor
    # session's answer before an import is tried), zink's refusal of an fd, or VLC's own warning about the EGL image.
    refused=$(grep -m1 -iE 'tva: vaDeriveImage:|vaDeriveImage: operation failed|not an AHardwareBuffer|Can.t create Image|no hw decoder modules matched' "$work/vlc.log")
    if [ "$status" -gt 128 ]; then
        fail "i) VLC died on signal $((status - 128)) before it played anything:"
        tail -5 "$work/vlc.log" | evidence
    elif [ -n "$hwdecode" ] && [ -n "$converter" ]; then
        pass "i) VLC decoded in hardware: $(echo "$hwdecode" | sed -e 's/^[^:]*: //' -e 's/ *$//')"
        [ -n "$derived" ] && echo "   $(echo "$derived" | sed -e 's/^tva: //')"
        echo "   its converter: $(echo "$converter" | sed -e 's/^[^:]*: using //' -e 's/ *$//')"
    elif [ "$vendor_session" -eq 1 ] && [ -n "$refused" ]; then
        # The one failure Mesa cannot fix, and now says so before anything is imported: VLC asks for a shape this
        # driver has no way to express.
        note "i) VLC plays in software on this driver, by design: $(echo "$refused" | sed -e 's/^[^:]*: //' -e 's/ *$//')"
        note "   (converter_vaapi.c, tc_vaegl_get_pool) derives ONE image - one fd, luma at offsets[0] as R8, chroma at"
        note "   offsets[1] as GR88 - and imports both planes from that fd.  The Qualcomm ICD imports AHardwareBuffers"
        note "   only: one whole buffer per import, one format each, no offset into an allocation, and a 420_888 AHB"
        note "   comes back as an external-format YUV image (sampler conversion), not as planes zink can sample.  So the"
        note "   bridge answers vaDeriveImage() with OPERATION_FAILED on that driver and VLC takes its own path without"
        note "   a failed import; the surface's own export (vaExportSurfaceHandle, what mpv imports) is untouched and"
        note "   still zero-copy.  A one-fd image with two plane formats is a VLC-side requirement this driver cannot meet."
    else
        fail "i) VLC fell back to software decoding:"
        { [ -n "$refused" ] && echo "$refused"; grep -m3 -iE 'gl error|warning:|removing module' "$work/vlc.log"; } | head -5 | evidence
        tail -3 "$work/vlc.log" | evidence
    fi
fi

echo
if [ "$failures" -eq 0 ]; then
    echo "${green}All checks passed.${plain}"
else
    echo "${red}$failures check(s) failed.${plain} Run linux/hwvideo/phone-check.sh as well (a)-d): Chrome, mpv, DRI3)."
fi
exit "$failures"
