#!/bin/sh
# The phone's VA-API driver: one Mesa build (lfdevs' termux-va fork) whose gallium-VA target decodes on MediaCodec.
#
# The artifact this makes is the GPU bundle's video/ directory, and it holds one file:
#   backend/termuxva_drv_video.so
# Nothing else is per-application any more: DRI3 BuffersFromPixmap is the X server's (lorie/tod-glamor.c), and the
# DSO libva opens is xdesk-core's, installed system-wide by linux/hwvideo (a facade that opens this one RTLD_LOCAL).
#
# --prefix=/usr, not meson's /usr/local: xdesx-gpu-env also copies this DSO to the bundle's graphics/ and puts that
# directory first in LD_LIBRARY_PATH, so in a vendor session libGLX_mesa/libEGL_mesa load it as their libgallium - it is
# the GL driver there, not only the VA backend. Mesa reads its driconf files from DATADIR/drirc.d, and DATADIR is the
# build prefix: at /usr/local that is /usr/local/share/drirc.d, which nothing installs, so the zink entry in
# zink-drirc-chromium.patch was never read in a vendor session and Chrome's GPU process kept dying on ANGLE's Qualcomm
# path (measured on the phone: the bundle reports GL_VENDOR "Mesa"; with DRIRC_CONFIGDIR=/usr/share/drirc.d the same DSO
# reports "angleisbroken (Vivante)"). /usr and /etc are also what build-system-gl.sh builds with, so both libgalliums
# read the same files. Nothing else in this build depends on the prefix: the DSO's only other absolute path is
# /usr/lib/xdesk/hwvideo/libxdesk-ahbfd.so.
#
# gles2 stays enabled even though nothing here draws with GLES: the DSO is the whole GL of a vendor session, and
# Firefox asks it for an OpenGL ES context. glxtest's EGL probe (toolkit/xre/gfxtest/glxtest.cpp, get_egl_gl_status)
# chooses a config with EGL_OPENGL_ES2_BIT and creates an ES3 context on every aarch64 build - aarch64 means GLES to
# Firefox, always - and only after that does it query the display's EGLDevice for EGL_DRM_DEVICE_FILE_EXT /
# EGL_DRM_RENDER_NODE_FILE_EXT, the node it hands to its VA-API test. A libgallium without GLES (HAVE_OPENGL_ES_2=0,
# _mesa_initialize_context() returning GL_FALSE for API_OPENGLES2) fails that context creation, so the probe never
# reaches the device query, glxtest falls back to glx_probe (which records no DRM_RENDERDEVICE at all), and Firefox's
# VA-API test gets an empty path: "vaapitest: VA-API test failed: failed to open renderDeviceFD". The system Mesa is
# built with -Dgles2=enabled already; this is the same one line for the bundle.
# Build in an arm64 Ubuntu 26.04 container: build-backend.sh OUT
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1
export DEBIAN_FRONTEND=noninteractive
sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
apt-get update -qq
apt-get build-dep -y --no-install-recommends mesa
apt-get install -y --no-install-recommends git ca-certificates glslc glslang-tools libarchive-dev libxcb-shm0-dev libxfixes-dev libvulkan-dev libva-dev libgl-dev libxrandr-dev
mesa=$(mktemp -d)
trap 'rm -rf "$mesa"' EXIT
cd "$mesa"
git init -q
git fetch -q --depth=1 https://github.com/n2ray/mesa-for-android-container.git b67039566476b60f826249430b01203c495d41a8
git checkout -q --detach FETCH_HEAD
git apply "$src/coherent-write.patch" "$src/zink-window-blits.patch" "$src/zink-cubemap-cfg.patch" "$src/zink-cube-sampler-bind.patch" "$src/va-bridge-screen-x11.patch" "$src/va-bridge-x11-no-backend.patch" "$src/zink-dmabuf-semaphore-guard.patch" "$src/zink-kms-handle-without-prime.patch" \
    "$src/va-bridge-ahb-rgb.patch" "$src/va-bridge-ahb-nv12.patch" "$src/va-bridge-derive-image.patch" "$src/zink-ahb-import.patch" "$src/zink-drirc-chromium.patch"
meson setup out --prefix=/usr --sysconfdir=/etc -Dplatforms=x11,wayland -Dgallium-drivers=freedreno,zink \
    -Dfreedreno-kmds=kgsl -Dgallium-va=enabled -Dtermux-va-bridge=enabled \
    -Dtermux-va-wayland-shim=enabled -Dvideo-codecs=all -Dvulkan-drivers= \
    -Dllvm=disabled -Dbuildtype=release -Dglx=dri -Degl=disabled \
    -Dgles1=disabled -Dgles2=enabled -Dopengl=true
# A build whose libgallium has no ES state tracker passes every other check and then fails a browser's EGL probe:
# refuse it here, where the option is written.
grep -aq -- '-DHAVE_OPENGL_ES_2=1' out/build.ninja ||
    { echo "build-backend.sh: libgallium is built without OpenGL ES (gles2)" >&2; exit 1; }
target=src/gallium/targets/dri/libgallium-27.0.0-devel.so
ninja -C out "$target"
# The prefix is the fix and a wrong one is silent until a phone's GPU process dies: refuse a build whose libgallium does
# not name the system's driconf directory (DATADIR/drirc.d), where xdesk-core installs 00-zink-defaults.conf.
grep -aq -- '/usr/share/drirc.d' "out/$target" ||
    { echo "build-backend.sh: $target does not read /usr/share/drirc.d (meson prefix is not /usr)" >&2; exit 1; }
install -D -s -m 755 "out/$target" "$out/backend/termuxva_drv_video.so"
