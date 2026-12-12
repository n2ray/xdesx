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
#   d) ANGLE's Qualcomm fragment-output path is off and no drirc entry spoofs the vendor: the session exports
#      ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations, which is what keeps ANGLE from writing Skia's
#      dual-source shader as two outputs at location 0 (a link error that kills Chrome's, and Steam's webhelper's,
#      GPU process).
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
#   j) The session's outputs: every connected output is lit, and the display the desktop is drawn on is the external
#      one - the app's own answer (_XDESX_TARGET_DISPLAY), because the X server has one output whichever Android display
#      hosts it. A run with only the phone's own screen has not verified the 1.0 bar's external display, so it says so
#      as MANUAL - and a run in one session kind says the other was not run.
#   k) the extension matrix a game needs of this driver (check/gpu-extensions-check.sh owns it): the Vulkan 1.3
#      extensions DXVK 2.x and VKD3D-Proton refuse a driver without, then the ones whose absence only costs speed or a
#      visual difference, each row saying which. No display needed: it reads vulkaninfo and eglinfo.
#   l) the display's settings are the panel's: it owns _XSETTINGS_S0, and the Gdk/WindowScalingFactor it publishes is the
#      scale the panel itself draws at (_XDESX_PANEL_SCALE). A settings daemon started in the guest can take the selection
#      over, and then GTK programs draw at 1x while the panel draws at its own scale - the two sizes come apart, with
#      nothing in any log to say why. The panel takes the selection back (panel-dpi.h) and this is what says it did.
#
# A tool the check needs, or a question it could not ask, is a NOTE by hand and a FAIL in the gate (all.sh sets
# XDESK_CHECK_GATE=1 and installs the tools): a check that skips its own assertion has proved nothing. What only a
# human can judge is printed as a MANUAL line.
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
# What only a human can judge. In the gate (all.sh) a MANUAL line is "not verified", never a PASS.
manual() { echo "MANUAL $*"; }
# An item that could not be measured: a NOTE by hand, a FAIL in the gate, because a check that could not ask its
# question must not read as a pass.
unmet() { if [ "${XDESK_CHECK_GATE:-0}" = 1 ]; then fail "$*"; else note "$*"; fi; }
# A tool this check needs: its absence is a FAIL in the gate, a NOTE with the package to install by hand.
need() { command -v "$1" >/dev/null 2>&1 && return 0; unmet "$2"; return 1; }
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
[ "${XDESK_VENDOR_VULKAN:-0}" = 1 ] && vendor_session=1
tarball_id=$(sed -n 's/^MESA_ID=//p' /usr/lib/xdesk/xdesk-gpu 2>/dev/null)
echo "XDesk display check - DISPLAY=${display:-(unset)}, session=$( [ "$vendor_session" -eq 1 ] && echo "vendor (XDESK_VENDOR_VULKAN=1)" || echo "plain" ), Mesa=${tarball_id:-<none>}"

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
# The install bar's other half (survey 9.6): exactly one Mesa, recorded in one place, with Ubuntu's pinned so an update
# cannot put a second one beside it. Asserted here because the record lives in the guest.
if [ -r /var/lib/xdesk/gpu ] && [ "$(grep -c '^mesa ' /var/lib/xdesk/gpu 2>/dev/null)" = 1 ]; then
    pass "b) one Mesa recorded in /var/lib/xdesk/gpu: $(sed -n 's/^mesa //p' /var/lib/xdesk/gpu | head -1)"
else
    fail "b) /var/lib/xdesk/gpu does not record one Mesa: $(head -2 /var/lib/xdesk/gpu 2>/dev/null | tr '\n' ' ')"
fi
if [ -r /etc/apt/preferences.d/xdesk-mesa ]; then
    pass "b) Ubuntu's Mesa is pinned (/etc/apt/preferences.d/xdesk-mesa): an apt update cannot put a second one back"
else
    fail "b) /etc/apt/preferences.d/xdesk-mesa is missing: an apt update may overwrite the pinned driver"
fi
if [ "$vendor_session" -eq 1 ]; then
    bundle=${XDESK_GPU_DIR:-}
    if [ -n "$bundle" ] && [ -e "$bundle/vendor.json" ]; then
        pass "b) the vendor session's bundle is the Vulkan runtime ($bundle)"
        for f in vendor.json xdesx-vendor-wsi.json deps; do
            [ -e "$bundle/$f" ] || note "b) $bundle/$f is missing: the vendor driver needs it"
        done
    else
        fail "b) a vendor session without an unpacked bundle (XDESK_GPU_DIR=${bundle:-unset})"
    fi
fi

# c) OpenGL ES, at run time: es2_info creates an ES2 context on the X display, eglCreateContext with ES3 is what
# Firefox's glxtest does, and a libgallium without the ES state tracker fails both.
echo
echo "c) OpenGL ES"
if [ -z "$display" ]; then
    note "c) no DISPLAY: skipped (run this in the desktop's terminal)"
elif need es2_info "c) es2_info is missing (sudo apt install mesa-utils): OpenGL ES was not asked"; then
    if timeout 20 es2_info >"$work/es2.log" 2>&1 && grep -qiE '^GL_RENDERER' "$work/es2.log"; then
        pass "c) $(grep -iE '^GL_RENDERER' "$work/es2.log" | head -1)"
        echo "   driver: $(driver_name "$(grep -iE '^GL_RENDERER' "$work/es2.log" | head -1)")"
    else
        fail "c) es2_info could not create an ES context (a libgallium without GLES):"
        evidence "$work/es2.log" | tail -5
    fi
fi

# d) ANGLE's Qualcomm fragment-output path, and that no per-executable entry answers ANGLE's vendor question any more.
echo
echo "d) ANGLE's Qualcomm fragment-output path (Chrome's and Steam's GPU processes)"
case "${ANGLE_FEATURE_OVERRIDES_DISABLED:-}" in
    *explicitFragmentLocations*)
        pass "d) the session turns explicitFragmentLocations off (ANGLE_FEATURE_OVERRIDES_DISABLED), so every Chromium-based program links Skia's dual-source shader" ;;
    "")
        fail "d) ANGLE_FEATURE_OVERRIDES_DISABLED is not set in this session (xdesk-session exports it): ANGLE writes Skia's dual-source shader as two outputs at location 0 and the GPU process dies on the link error" ;;
    *)
        fail "d) ANGLE_FEATURE_OVERRIDES_DISABLED is \"$ANGLE_FEATURE_OVERRIDES_DISABLED\", which does not turn explicitFragmentLocations off" ;;
esac
if [ -z "$display" ]; then
    note "d) no DISPLAY: the GL vendor was not asked (run this in the desktop's terminal)"
elif need glxinfo "d) glxinfo is missing (sudo apt install mesa-utils): the GL vendor was not asked"; then
    vendor=$(MESA_DRICONF_EXECUTABLE_OVERRIDE=chrome timeout 20 glxinfo -B 2>/dev/null | sed -n 's/^OpenGL vendor string: //p' | head -1)
    case "$vendor" in
        *angleisbroken*) fail "d) a drirc entry still spoofs the GL vendor for Chrome's name (\"$vendor\"); the phone reports the vendor it has now (zink-drirc-chromium.patch is deleted)" ;;
        "")              fail "d) glxinfo answered nothing on $display: the GL vendor was not read" ;;
        *)               pass "d) Mesa reports \"$vendor\" under Chrome's name: its own answer, no Chromium-only entry" ;;
    esac
fi

# e) The renderer is the GPU's.
echo
echo "e) the renderer"
if [ -z "$display" ]; then
    note "e) no DISPLAY: skipped"
else
    renderer=""
    asked=""
    for program in "eglinfo -B -p x11" "glxinfo -B"; do
        command -v "${program%% *}" >/dev/null || continue
        asked=$program
        # shellcheck disable=SC2086 # the program and its options above are meant to be split
        timeout 30 $program >"$work/egl.log" 2>&1 || continue
        renderer=$(grep -iE 'renderer' "$work/egl.log" | head -1)
        [ -n "$renderer" ] && break
    done
    if [ -z "$renderer" ] && [ -z "$asked" ]; then
        fail "e) neither eglinfo nor glxinfo is installed: no renderer was asked (sudo apt install mesa-utils)"
    elif [ -z "$renderer" ]; then
        fail "e) $asked answered no renderer on $display: the GL stack said nothing:"
        evidence "$work/egl.log" | tail -5
    elif echo "$renderer" | grep -qiE 'llvmpipe|softpipe|swrast|software rasterizer'; then
        fail "e) the renderer is the CPU's: $renderer"
    else
        pass "e) $renderer"
        echo "   Vulkan driver: $(driver_name "$renderer")"
        if [ "$vendor_session" -eq 1 ] && echo "$renderer" | grep -q MESA_TURNIP; then
            note "e) a vendor session rendering on Turnip: XDESK_VENDOR_VULKAN is set but the ICD is not in effect"
        fi
        if [ "$vendor_session" -eq 0 ] && echo "$renderer" | grep -q QUALCOMM_PROPRIETARY; then
            note "e) a plain session rendering on the vendor driver: is XDESK_VENDOR_VULKAN in the environment?"
        fi
    fi
fi

# f) VA-API: the driver is found with nothing in libva's environment, and the node's own name is what libva asks for.
echo
echo "f) VA-API"
if [ -z "$(command -v vainfo || true)" ]; then
    unmet "f) vainfo is missing (sudo apt install vainfo): VA-API was not asked"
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
if [ -z "$(command -v mpv || true)" ]; then
    unmet "g) mpv is missing (sudo apt install mpv): the decoder was not exercised"
elif [ -z "$display" ]; then
    note "g) no DISPLAY: skipped"
elif [ ! -r "$clip" ]; then
    unmet "g) no $clip (set XDESK_CLIP): the decoder was not exercised (all.sh installs it as ~/cbt/v.mp4)"
else
    timeout 60 mpv --hwdec=vaapi --vo=gpu --gpu-api=opengl --gpu-context=x11egl --length=8 \
        --msg-level=vd=info,vo=info "$clip" >"$work/mpv.log" 2>&1
    status=$?
    if [ "$status" -ne 0 ]; then
        fail "g) mpv did not complete playback (status $status)"
        evidence "$work/mpv.log" | tail -5
    elif grep -qiE 'falling back to software decoding|using software decoding' "$work/mpv.log"; then
        fail "g) mpv fell back to software decoding"
    elif grep -qi 'using hardware decoding (vaapi)' "$work/mpv.log"; then
        pass "g) $(grep -i 'using hardware decoding' "$work/mpv.log" | head -1)"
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
if [ "$with_firefox" -eq 0 ]; then
    manual display/h-firefox "Firefox's EGL/VA-API probe was skipped (--without-firefox): this run did not test it"
elif [ -z "$gfxtest" ]; then
    unmet "h) no gfxtest (only the firefox package ships it: sudo apt install firefox): Firefox's probe was not run"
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
if [ "$with_vlc" -eq 0 ]; then
    manual display/i-vlc "VLC was skipped (--without-vlc): this run did not test it"
elif [ -z "$(command -v vlc || true)" ]; then
    unmet "i) vlc is missing (sudo apt install vlc): VLC's converter was not run"
elif [ -z "$display" ]; then
    note "i) no DISPLAY: skipped"
elif [ ! -r "$clip" ]; then
    unmet "i) no $clip (set XDESK_CLIP): VLC was not exercised (all.sh installs it as ~/cbt/v.mp4)"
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

# j) The outputs. The 1.0 bar is "both Vulkan drivers and an external display". A screen that is connected and dark is a
#    FAIL. Which display the desktop is actually drawn on, one output or not, only the app knows (TargetDisplay: the
#    phone's own screen, also the virtual one it presents the desktop in on the phone, or a monitor), and the X server
#    publishes its answer on the root as _XDESX_TARGET_DISPLAY (lorieConfigureNotify, next to _XDESX_FRAME_CAP). A run
#    on the phone's own screen has not verified the bar and says so as MANUAL - never as a pass.
echo
echo "j) the outputs"
if [ -z "$display" ]; then
    note "j) no DISPLAY: skipped"
elif [ -z "$(command -v xrandr || true)" ]; then
    unmet "j) xrandr is missing (sudo apt install x11-xserver-utils): the outputs were not listed"
else
    outputs=$(timeout 20 xrandr --query 2>&1)
    connected=$(printf '%s\n' "$outputs" | awk '/^[^ ]+ connected/ {n++} END {print n+0}')
    active=$(printf '%s\n' "$outputs" | awk '/^[^ ]+ connected/ && /[0-9]+x[0-9]+\+[0-9-]+\+[0-9-]+/ {n++} END {print n+0}')
    if [ "$connected" -eq 0 ]; then
        fail "j) xrandr lists no connected output: the desktop has no screen"
    elif [ "$active" -lt "$connected" ]; then
        fail "j) $active of $connected connected output(s) are lit: a screen is connected and dark"
        printf '%s\n' "$outputs" | grep ' connected' | evidence
    else
        pass "j) every connected output is lit: $(printf '%s\n' "$outputs" | awk '/^[^ ]+ connected/ {print $1}' | tr '\n' ' ')"
    fi
    if ! need xprop "j) xprop is missing (sudo apt install x11-utils): which display the desktop is on was not read"; then
        :
    else
        target=$(timeout 20 xprop -root -notype _XDESX_TARGET_DISPLAY 2>/dev/null | sed -n 's/^_XDESX_TARGET_DISPLAY = //p' | tr -d '"')
        case "$target" in
            external)
                pass "j) the desktop is on an external display (XDesk's own answer: _XDESX_TARGET_DISPLAY=external)" ;;
            builtin)
                manual display/j-screen "the desktop is on the phone's own screen: the 1.0 bar's external display was not verified - plug one in and rerun" ;;
            "")
                unmet "j) the root has no _XDESX_TARGET_DISPLAY: the app has not said which display the desktop is on" ;;
            *)
                unmet "j) _XDESX_TARGET_DISPLAY is \"$target\", which this check does not know: which display the desktop is on was not read" ;;
        esac
    fi
fi
# k) The extension matrix of the driver this session runs: what DXVK 2.x, VKD3D-Proton and zink cannot run without,
#    one row each with the reason it is asked for. check/gpu-extensions-check.sh owns the table; it reads vulkaninfo's
#    device extensions and eglinfo's GL version, so it needs no display and answers the same over SSH.
echo
echo "k) what a game needs of this driver (check/gpu-extensions-check.sh)"
if gpu=$(bash "$(dirname "$0")/gpu-extensions-check.sh" 2>&1); then
    pass "k) every extension DXVK, VKD3D-Proton and zink cannot run without is there"
else
    fail "k) the driver is short of $(printf '%s\n' "$gpu" | grep -c '^FAIL') of them (check/gpu-extensions-check.sh)"
fi
printf '%s\n' "$gpu" | grep -E '^(FAIL|NOTE)' | sed 's/^/     /'

# l) The display's settings: the panel owns _XSETTINGS_S0 and the scale it publishes there is the scale it draws at. The
#    panel's own number is on the root (_XDESX_PANEL_SCALE, panel-dpi.h); the packet GTK programs read is only legible to
#    a program, so xprobe.py reads it. A guest settings daemon that took the selection over makes the two disagree, which
#    is the assertion; the owner's pid is compared only where the panel's own process is visible (it runs on the app's
#    side of the sandbox, not in the guest this check runs in), so from the guest it is printed, not matched.
echo
echo "l) the display's settings (XSETTINGS)"
panel_scale=""
if [ -n "$display" ] && command -v xprop >/dev/null 2>&1; then
    panel_scale=$(timeout 20 xprop -root -notype _XDESX_PANEL_SCALE 2>/dev/null | sed -n 's/^_XDESX_PANEL_SCALE = //p')
    panel_scale=$(printf '%s' "$panel_scale" | tr -dc '0-9')
fi
if [ -z "$display" ]; then
    note "l) no DISPLAY: skipped"
elif ! need python3 "l) python3 is missing: the display's settings were not read"; then
    :
elif ! need xprop "l) xprop is missing (sudo apt install x11-utils): the panel's scale was not read"; then
    :
elif [ -z "$panel_scale" ]; then
    unmet "l) the root has no _XDESX_PANEL_SCALE: no panel of this session published the display's settings"
elif ! settings=$(timeout 20 python3 "$(dirname "$0")/xprobe.py" xsettings 2>&1); then
    unmet "l) xprobe.py xsettings failed: the panel's settings were not read"
    printf '%s\n' "$settings" | tail -3 | evidence
else
    owner=$(printf '%s\n' "$settings" | sed -n 's/^owner=//p' | head -1)
    owner_pid=$(printf '%s\n' "$settings" | sed -n 's/^pid=//p' | head -1)
    factor=$(printf '%s\n' "$settings" | sed -n 's|^Gdk/WindowScalingFactor=||p' | head -1)
    dpi=$(printf '%s\n' "$settings" | sed -n 's|^Xft/DPI=||p' | head -1)
    # what the panel's own scale means for the two numbers it publishes: Gdk/WindowScalingFactor is a whole window scale
    # (200% -> 2), Xft/DPI is in 1024ths of a point and (96 * scale + 50) / 100 in points (150% -> 144)
    want_factor=$((panel_scale / 100)); [ "$want_factor" -lt 1 ] && want_factor=1
    want_dpi=$(((96 * panel_scale + 50) / 100))
    panel_pid=$(pgrep -f 'bin/xfce4-panel' 2>/dev/null | head -1)
    if [ -z "$owner" ] || [ "$owner" = "0x0" ]; then
        fail "l) no one owns _XSETTINGS_S0: GTK programs draw at 1x while the panel draws at ${panel_scale}%"
    elif [ -n "$panel_pid" ] && [ "$owner_pid" != "$panel_pid" ]; then
        fail "l) _XSETTINGS_S0 is held by window $owner, pid ${owner_pid:-?}, not by the panel (pid $panel_pid): a settings manager in the guest owns this display's scale"
    else
        pass "l) the panel owns the display's settings: window $owner, pid ${owner_pid:-?}, panel scale ${panel_scale}%"
    fi
    if [ "$dpi" = none ] || [ -z "$dpi" ]; then
        fail "l) the XSETTINGS packet carries no Xft/DPI: GTK programs fall back to 96 while the panel draws at ${panel_scale}%"
    elif [ "$((dpi / 1024))" != "$want_dpi" ]; then
        fail "l) Xft/DPI is $((dpi / 1024)) pt in _XSETTINGS_SETTINGS, the panel's scale ${panel_scale}% is $want_dpi"
    else
        echo "   Xft/DPI $((dpi / 1024)) pt"
    fi
    if [ "$factor" = none ] || [ -z "$factor" ]; then
        fail "l) the XSETTINGS packet carries no Gdk/WindowScalingFactor: GTK programs draw at 1x while the panel draws at ${panel_scale}%"
    elif [ "$factor" -ne "$want_factor" ]; then
        fail "l) Gdk/WindowScalingFactor is $factor, the panel's scale ${panel_scale}% is $want_factor: GTK programs and the panel size differently"
    else
        echo "   Gdk/WindowScalingFactor $factor"
    fi
fi

if [ "$vendor_session" -eq 0 ]; then
    manual display/vendor "the vendor session (XDESK_VENDOR_VULKAN=1) was not run: this run was the plain one, and 1.0 asks for both drivers"
else
    manual display/plain "the plain session was not run: this run was the vendor one, and 1.0 asks for both drivers"
fi
manual display/picture "the picture itself: colour, orientation, sharpness, no tearing, on the phone's screen and on the external one"

echo
if [ "$failures" -gt 0 ]; then
    echo "${red}$failures check(s) failed.${plain} Run linux/hwvideo/phone-check.sh as well (a)-d): Chrome, mpv, DRI3)."
    exit "$failures"
fi
if [ -z "$display" ]; then
    # a) and b) are file and driver facts and hold over SSH; c)-l) are what a display is needed for, and a run that
    # asserted none of them is not a pass.
    echo "${yellow}PARTIAL${plain} — no DISPLAY: c)-l) were not asked. Run it in the desktop's terminal for a verdict."
    exit 3
fi
echo "${green}All checks passed.${plain}"
exit 0
