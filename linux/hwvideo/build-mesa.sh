#!/bin/sh
# The phone's Mesa: one build, one patch series, serving everything the built-in Ubuntu runs on the GPU.
#
# GL (Zink over Vulkan, on the X server) and EGL/GLES, GBM, Vulkan (Turnip on KGSL) and VA-API (the termux-va bridge
# decoding on MediaCodec): all of it is this one tarball, unpacked over / by xdesk-gpu, in both kinds of session - Zink
# over Turnip and Zink over the vendor Vulkan driver. There is no second Mesa anywhere: the APK's GPU bundle carries the
# vendor Vulkan runtime (ICD, hybris, the WSI layer) and nothing of Mesa, and libva's driver is the tarball's own
# dri/termuxva_drv_video.so - a symlink into this libgallium, the same file the desktop draws with.
#
# The source is lfdevs' tree at the commit their mesa-27.0.0-devel-20261025-r2 tarball was built from, and the build is
# theirs: the same meson options as their .github/workflows/build.yml (job ubuntu-resolute) and the same install-and-tar
# packaging, so the layout and the file list stay theirs (linux/hwvideo/mesa-filelist.txt, which check-mesa-filelist.sh
# diffs a build against) - plus one symlink of ours (see the end) and the patches below.
#
# Why a rebuild at all: lfdevs' Zink crashes Chrome and mpv on this X server, their Turnip hides the dma-buf semaphore
# extension the desktop's implicit sync is, and the VA bridge needs what a session here has that their CI never sees.
# Every change is one file in linux/hwvideo/mesa-patches, applied in this order (the list is the order: the VA patches
# build on each other, the zink ones are independent):
#
#   zink-window-blits              zink's window-system blits on XDesk's X server (the desktop's GL is zink)
#   zink-cubemap-cfg               cubemap sampling: the lowering left stale control-flow metadata
#   zink-cube-sampler-bind         ...and the cube bit was cleared on a rebind the desktop then sampled from
#   zink-dmabuf-semaphore-guard    no call through a NULL vkImportSemaphoreFdKHR: Turnip without dma-buf sync
#   zink-timestamp-without-the-gpu a timestamp the driver cannot read (KGSL's device counter) is said once and answered
#                                  from the host clock, not 60 times a second as an error line and a stack value
#   zink-kms-handle-without-prime  no drmPrimeFDToHandle on KGSL, which has dma-bufs and no GEM handles
#   zink-ahb-import                an AHardwareBuffer as a dma-buf, and zink importing one: through the fd table this
#                                  same libgallium holds (src/util/xdesk_ahb.c); says dma-buf import only where there is none
#   zink-pdev-without-drm-props    zink's own device choice with a render-node fd that no Vulkan driver can name: on
#                                  KGSL Turnip does not advertise VK_EXT_physical_device_drm, so the major/minor match
#                                  never answers and every EGL display made from /dev/dri/renderD128 fell back to
#                                  llvmpipe (and Chrome's gbm_bo_import with it)
#   program-binary-says-why        a program binary Mesa refuses says why, in the program's own info log: the
#                                  header's blake3 is the driver key (for zink the Vulkan pipelineCacheUUID, its
#                                  driconf block and its compiler workarounds), so a binary that the other driver
#                                  serialized can never load here - and until now the app saw GL_LINK_STATUS false
#                                  with an empty info log, which is ANGLE's "Program link or binary loading failed
#                                  with no info log", a line that names neither the driver nor the cache
#   gbm-says-which-buffer          gbm's dumb-buffer fallback and the fd it cannot give say why: on a driver with
#                                  no dma-buf export every shareable allocation fails at the first step, and the
#                                  fd's errno is whatever the call before left behind - which is how
#                                  "Failed to export buffer to dma_buf: Inappropriate ioctl for device" was read as
#                                  an ioctl failure for three rounds (measured: tools/webgl-bench/probes)
#   zink-ahb-session-socket         ...and a buffer the process that decoded it registered is served to the process that
#                                  samples it: one socket per producing process in the session's own directory, the
#                                  platform's AHardwareBuffer handle over it, so Firefox's compositor imports a frame its
#                                  RDD process decoded as the AHardwareBuffer it is.  Measured on the phone:
#                                  linux/hwvideo/ahb-session-test.c
#   turnip-external-semaphore-fd   VK_KHR_external_semaphore_fd advertised to every client: zink's dma-buf implicit
#                                  sync is that extension, and it was hidden whenever TERMUX_VA_BRIDGE was set - which
#                                  the session sets for everything
#   xdesk-kopper                   LIBGL_KOPPER_DISABLE cannot be honoured where the Vulkan driver exports no dma-buf:
#                                  zink would present through loader_dri3, which needs exactly that export, and the
#                                  window then never gets a frame (black, no line anywhere). XDESK_KOPPER=1, set by a
#                                  vendor session, keeps kopper on and says once who asked otherwise (Steam's
#                                  steamwebhelper.sh). After zink-ahb-import: both add files to files_mesa_util.
#   va-bridge-screen-x11           the VA bridge's own screen on X11: a session that named TERMUX_VA_GPU_BACKEND=kgsl/sw
#                                  decodes on the bridge's screen instead of the display driver
#   va-bridge-x11-no-backend       ...and so does a program that named no backend at all (SSH login, service, helper)
#   va-bridge-vpp-producer-fence   the VPP waits for the producer's fence when it samples an imported PRIME buffer
#                                  (XDESK_VPP_WAIT): after a paused seek Chrome could sample the old picture
#   va-bridge-h264-pps-defaults    H.264 PPS default reference counts from the slice's override flag: a wrong default
#                                  made the decoder read the slice header at the wrong offset, and H.264 with B-frames
#                                  stalled after a few frames
#   va-bridge-av1-obus             Chrome's own AV1 OBUs instead of rebuilt ones (rebuilt OBUs did not decode, and
#                                  waiting for the next descriptor to infer the refresh masks stalled for 5 s)
#   va-bridge-ahb-rgb              the VA bridge's RGB32 output surfaces are AHardwareBuffers in a vendor session -
#                                  the session with the hybris linker, which is the thing the allocator needs
#                                  (Chrome's path on the vendor Vulkan driver: zink cannot import its dma-buf)
#   va-bridge-ahb-nv12             ...and a decoded NV12 surface is two of them, one per plane (Y R8, UV R8G8), which
#                                  is the shape mpv's per-plane EGL import needs on that driver
#   va-bridge-derive-image         vaDeriveImage() for a surface that is not one buffer: the bridge copies the planes
#                                  into one linear dma-buf (through each plane's own dma-buf, so an imported
#                                  AHardwareBuffer is copied the same way as a dma-heap surface), which is the only shape
#                                  a derived image can have (VLC 3's X11 converter derives NV12, acquires a DRM_PRIME
#                                  handle for the image and imports image.offsets[]/pitches[] as two EGLImages)
#   va-bridge-nv12-single-write    ...and the two planes of a spaced NV12 allocation are one dma-buf: one write section
#                                  per frame, not one per plane (XDESK_VA_BATCH_WRITE)
#   va-bridge-defaults             the driver needs no environment: the bridge is the decoder this Mesa has (nothing
#                                  else can be behind libva's driver here), it decodes on KGSL, exports through DRI3,
#                                  waits for the producer's fence in the VPP, writes once per frame and passes Chrome's
#                                  AV1 OBUs as they come - each is the default now, not a switch.  A program started
#                                  from the desktop, from SSH or from a systemd unit decodes the same; only libva's
#                                  driver *name* (LIBVA_DRIVER_NAME: an X display cannot give it one) is still told
#   va-bridge-never-withhold       an H.264 access unit is submitted when the client gives it, never held back while
#                                  the bridge works out the PPS reference defaults (the CSD follows the new picture
#                                  instead), and a picture the daemon does not produce fails after an idle interval
#                                  instead of waiting forever: mpv maps a frame before it feeds the next one, so a
#                                  withheld access unit froze the player on a window that could not be closed
#   va-bridge-av1-rebuild          libavcodec's AV1 VA-API path - Firefox's and mpv's - hands a tile group's payload,
#                                  not OBUs, so that picture is rebuilt from the descriptor instead of ending the
#                                  session at its first frame; the rebuilt 1080p frame no longer carries a stray zero
#                                  byte before its tiles, skip_mode_present follows the reference order hints the
#                                  bridge now tracks, and a picture that is not 8-bit is refused before the vendor
#                                  decoder is given it
#   va-bridge-av1-rebuild-fix      the sequence header advertises the capabilities VA-API does not carry and the
#                                  frame header carries the picture's own values (enable_restoration, the screen
#                                  content choice); a rebuilt hidden picture is submitted as a shown frame instead of
#                                  being presented by a synthetic show_existing_frame a decoder rejects (its
#                                  showable_frame is 0); the second AV1 submission path, unreachable since the
#                                  defaults, is deleted; and a session that answers no access unit with a frame is
#                                  refused after 2 s instead of spending the client's drain intervals
#   va-bridge-av1-refresh-and-motion refresh_frame_flags is the delta between two consecutive reference maps, computed
#                                  before the picture is sent (the shown picture of a temporal unit waits one
#                                  descriptor for it); global_motion_params() is written back from the descriptor with
#                                  the reference recentering the syntax uses, so a picture the decoder reads tile data
#                                  differently for is no longer written as an identity; and a transform that does not fit
#                                  the coding grid is refused on the client's own vaEndPicture
#   va-bridge-av1-shown-refresh    the picture that closes a temporal unit goes out the moment its descriptor arrives,
#                                  without the refresh its own map cannot name yet - a client that waits for the frame
#                                  before it sends the next descriptor (Firefox's sync/export, mpv's hwdec=vaapi map)
#                                  decoded one picture per drain interval otherwise - and the refresh is applied by
#                                  submitting the same picture once more, hidden, as soon as the next map names it
#   va-bridge-av1-obu-passthrough  a picture that carries the client's own OBUs is forwarded as it is: nothing is
#                                  appended to a hidden one to make it produce an output, and a picture that produces
#                                  none keeps no fence.  The appended show_existing_frame moved every picture's output
#                                  onto the unit before it, so Chrome's frames never reached its surfaces and it fell
#                                  back to software once its twelve-picture pipeline filled (round 68)
#   va-bridge-av1-hidden-output    ...except that a hidden picture the encoder shows later has to produce an output
#                                  after all: Chrome renders those frames from the surface the hidden picture was
#                                  decoded into, and a picture the decoder does not answer leaves it empty - half of
#                                  a YouTube stream's shown frames come through show_existing_frame, and they showed
#                                  the previous picture (round 75).  The bridge ends such a unit with a
#                                  show_existing_frame naming the slot the picture refreshes, read from the picture's
#                                  own header, and records that output on the picture's own unit
#
# Chrome's GPU process is not in this list any more. ANGLE writes layout(location = 0) on every fragment output
# without a location of its own when its explicitFragmentLocations is on, so Skia's dual-source blend shader carries
# two outputs at location 0 and index 0 and Mesa rightly refuses to link it (GLSL 4.60 4.4.2: a location without an
# index is index 0). No Mesa change makes that shader legal, and zink is not what decides it - llvmpipe with the same
# feature forced on fails identically. The session turns the feature off for every Chromium process instead
# (xdesk-session: ANGLE_FEATURE_OVERRIDES_DISABLED=explicitFragmentLocations, since ANGLE's own Qualcomm workarounds
# are gated "!isMesa && isQualcomm" and this one is not), so the entry this series used to carry - a drirc entry
# spoofing GL_VENDOR for the executables named chrome/chromium - is gone: it could never cover steamwebhelper or an
# Electron app, and the phone now reports the vendor it has.
#
# Run in an arm64 Ubuntu 26.04 container (the distribution lfdevs' resolute tarball is for): build-mesa.sh OUT writes
# OUT/mesa-for-android-container_<release>-<revision>_ubuntu_resolute_arm64.tar.gz, OUT/sha256sums.txt and
# OUT/packages.txt.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
patchdir=$src/mesa-patches
out=$1

# The upstream build this is, and this build's own name (what xdesk-gpu's MESA_ID/MESA_URL name)
SOURCE=b84f02a4514983ea9b2d96971cde72720c377320
RELEASE=27.0.0-devel-20261025-r2
REVISION=xdesk26
name=mesa-for-android-container_${RELEASE}-${REVISION}_ubuntu_resolute_arm64
patches="zink-window-blits zink-cubemap-cfg zink-cube-sampler-bind
         zink-dmabuf-semaphore-guard zink-timestamp-without-the-gpu zink-kms-handle-without-prime
         zink-ahb-import zink-ahb-session-socket zink-pdev-without-drm-props xdesk-kopper
         program-binary-says-why gbm-says-which-buffer
         turnip-external-semaphore-fd
         va-bridge-screen-x11 va-bridge-x11-no-backend va-bridge-vpp-producer-fence
         va-bridge-h264-pps-defaults va-bridge-av1-obus
         va-bridge-ahb-rgb va-bridge-ahb-nv12 va-bridge-derive-image va-bridge-nv12-single-write
         va-bridge-defaults va-bridge-never-withhold va-bridge-av1-rebuild
         va-bridge-av1-rebuild-fix va-bridge-av1-refresh-and-motion va-bridge-av1-shown-refresh
         va-bridge-av1-obu-passthrough va-bridge-av1-hidden-output va-bridge-ahb-lifetime
         vl-compositor-shared-pipe ahb-session-timeout"

export DEBIAN_FRONTEND=noninteractive
# lfdevs' build job installs exactly this and nothing else: the dependencies of Ubuntu's own mesa, git, ccache,
# libxfixes-dev and libarchive-dev. A different set builds a different libgallium.
sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
apt-get update -qq
# Ubuntu's mirrors 404 a package for a while when it is replaced (libheif, cups on 9 December): refresh and retry
apt_retry() { for _try in 1 2 3; do "$@" && return 0; sleep 5; apt-get update -qq || true; done; return 1; }
apt_retry apt-get build-dep -y --no-install-recommends mesa
apt_retry apt-get install -y --no-install-recommends git ca-certificates libxfixes-dev libarchive-dev

mesa=$(mktemp -d)
trap 'rm -rf "$mesa"' EXIT
cd "$mesa"
git init -q
git fetch -q --depth=1 https://github.com/n2ray/mesa-for-android-container.git "$SOURCE"
git checkout -q --detach FETCH_HEAD
[ "$(git rev-parse HEAD)" = "$SOURCE" ] || { echo "build-mesa.sh: not the source commit $SOURCE" >&2; exit 1; }
[ "$(sed -n '1p' VERSION)" = 27.0.0-devel ] || { echo "build-mesa.sh: VERSION is not 27.0.0-devel" >&2; exit 1; }

for p in $patches; do
    git apply "$patchdir/$p.patch" || { echo "build-mesa.sh: $p.patch does not apply to $SOURCE" >&2; exit 1; }
    echo "applied $p"
done

# lfdevs' options, unchanged (their build.yml, job ubuntu-resolute): freedreno+turnip for the phone's GPU, zink for the
# desktop's GL, gallium-VA with the termux-va bridge, glvnd, GLX over DRI. llvmpipe is what a VK_ICD-less program falls
# back to; virgl is what a VM session draws with. GLES is what a browser's EGL probe asks for first: Firefox's glxtest
# creates an ES3 context on every aarch64 build and only then queries the EGL device for the render node its VA-API test
# opens, so a libgallium without it leaves Firefox without a decoder path.
LLVM_CONFIG="$(find /usr/lib -maxdepth 3 -path '/usr/lib/llvm-*/bin/llvm-config' -type f | sort -V | tail -n 1)"
test -x "$LLVM_CONFIG"
export LLVM_CONFIG
meson setup build/ \
    --prefix=/usr \
    -Dplatforms=x11,wayland \
    -Dgallium-drivers=freedreno,zink,virgl,llvmpipe \
    -Dgallium-va=enabled \
    -Dtermux-va-bridge=enabled \
    -Dtermux-va-wayland-shim=enabled \
    -Dvideo-codecs=all \
    -Dgallium-mediafoundation=disabled \
    -Dvulkan-drivers=freedreno \
    -Dvulkan-layers= \
    -Degl=enabled \
    -Dgles2=enabled \
    -Dglvnd=enabled \
    -Dglx=dri \
    -Dlibunwind=disabled \
    -Dintel-rt=disabled \
    -Dmicrosoft-clc=disabled \
    -Dvalgrind=disabled \
    -Dgles1=disabled \
    -Dfreedreno-kmds=kgsl \
    -Dbuildtype=release
# A build whose libgallium has no ES state tracker passes every other check and then fails a browser's EGL probe:
# refuse it here, where the option is written.
grep -aq -- '-DHAVE_OPENGL_ES_2=1' build/build.ninja ||
    { echo "build-mesa.sh: libgallium is built without OpenGL ES (gles2)" >&2; exit 1; }
ninja -C build/

# Installed to a directory and tarred from it, as lfdevs do (DESTDIR + "tar -C dir ."): the tarball is unpacked over /
mkdir -p "$out"
DESTDIR=$PWD/install meson install -C build/
# The prefix is the fix and a wrong one is silent until a phone's GPU process dies: refuse a build whose libgallium does
# not name the system's driconf directory (DATADIR/drirc.d), where xdesk-core installs 00-zink-defaults.conf - the
# file the desktop's zink reads its own defaults from (cubemap quirks, the Neptunia entry).
grep -aq -- '/usr/share/drirc.d' install/usr/lib/aarch64-linux-gnu/libgallium-27.0.0-devel.so ||
    { echo "build-mesa.sh: libgallium does not read /usr/share/drirc.d (meson prefix is not /usr)" >&2; exit 1; }
# libva names a DRM display's driver after drmGetVersion, and XDesk's libdrm says "kgsl" for the phone's GPU node, so
# that name has to be in the tarball beside termuxva, which meson installs. Both are the one libgallium - the same file
# the desktop's GL is - and this symlink is the only file of ours in the tarball (mesa-filelist.txt records it).
ln -s termuxva_drv_video.so install/usr/lib/aarch64-linux-gnu/dri/kgsl_drv_video.so
tar -zcf "$out/$name.tar.gz" -C install .
rm -rf install
cd "$out"
sha256sum "$name.tar.gz" > sha256sums.txt
cat sha256sums.txt

# What the tarball needs from the system and does not carry, as packages (mesa-needs-packages.sh): it is `meson
# install`'s output, not a .deb, so nothing installs the libgallium's libLLVM.so.22.1 for us - xdesk-core has to Depend
# on it, and linux-apt.yml's packages job fails when its Depends is missing one of these. Written next to the tarball:
# the artifact carries both, and the list is only derivable where the tarball was built (that is where dpkg -S names
# the packages).
sh "$src/mesa-needs-packages.sh" "$name.tar.gz" packages.txt
