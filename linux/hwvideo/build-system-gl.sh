#!/bin/sh
# The system's Mesa: lfdevs' tarball, rebuilt from its source with this tree's patches (xdesk-gpu installs it).
#
# What xdesk-gpu was installing until now is lfdevs' prebuilt tarball
#   mesa-for-android-container_27.0.0-devel-20261025-r2_ubuntu_resolute_arm64.tar.gz
# (github.com/lfdevs/mesa-for-android-container, tag mesa-27.0.0-devel-20261025-r2, source commit b84f02a451), whose
# zink has the crashes this tree's patches fix. This script rebuilds exactly that tarball: the same source commit, the
# same meson options as lfdevs' own .github/workflows/build.yml (job ubuntu-resolute), the same install-and-tar
# packaging, so the layout and the file list stay theirs (linux/hwvideo/mesa-filelist.txt, which
# check-mesa-filelist.sh diffs a build against) - and only the code changes: the patches below.
#
# Which patches, and why (all in linux/chrome-zink/external-video, applied in this order):
#   zink-window-blits             zink's window-system blits on XDesk's X server (the desktop's GL is zink)
#   zink-cubemap-cfg              cubemap sampling: the lowering left stale control-flow metadata
#   zink-cube-sampler-bind        ...and the cube bit was cleared on a rebind the desktop then sampled from
#   va-bridge-screen-x11          the VA bridge's own screen on X11 (the tarball's termuxva driver is the same
#   va-bridge-x11-no-backend       libgallium; xdesk-gpu excludes the name, but the code in it is this build's)
#   zink-dmabuf-semaphore-guard   no call through a NULL vkImportSemaphoreFdKHR: Turnip without dma-buf sync
#   zink-timestamp-without-the-gpu a timestamp the driver cannot read (KGSL's device counter) is said once and answered
#                                 from the host clock, not 60 times a second as an error line and a stack value
#   turnip-external-semaphore-fd  VK_KHR_external_semaphore_fd advertised to every client: zink's dma-buf implicit
#                                 sync is that extension, and it was hidden whenever TERMUX_VA_BRIDGE was set - which
#                                 the session sets for everything
#   zink-kms-handle-without-prime no drmPrimeFDToHandle on KGSL, which has dma-bufs and no GEM handles
#   va-bridge-ahb-rgb             the VA bridge's RGB32 output surfaces are AHardwareBuffers in a vendor session
#                                 (Chrome's path on the vendor Vulkan driver: zink cannot import its dma-buf)
#   va-bridge-ahb-nv12            ...and a decoded NV12 surface is two of them, one per plane (Y R8, UV R8G8), which
#                                 is the shape mpv's per-plane EGL import needs on that driver
#   va-bridge-derive-image        vaDeriveImage() for a surface that is not one buffer: the bridge copies the planes
#                                 into one linear dma-buf (through each plane's own dma-buf, so an imported
#                                 AHardwareBuffer is copied the same way as a dma-heap surface), which is the only shape
#                                 a derived image can have (VLC 3's X11 converter derives NV12, acquires a DRM_PRIME
#                                 handle for the image, and imports image.offsets[]/pitches[] as two EGLImages - without
#                                 this VLC decodes in software)
#   zink-ahb-import               ...and zink imports one of them, through the fd table xdesk-core's
#                                 libxdesk-ahbfd.so holds; says dma-buf import only where there is no dma-buf import
#   zink-drirc-chromium           Chrome's GPU process: ANGLE takes the PCI vendor id for the GPU's vendor (0x5143,
#                                 which XDesk presents so Chrome's VA-API scan and libdrm agree), turns on
#                                 explicitFragmentLocations and miscompiles Skia's dual-source shaders into a link
#                                 error; zink reports a vendor ANGLE knows instead ("angleisbroken (Vivante)")
#   zink-pdev-without-drm-props   zink's own device choice with a render-node fd that no Vulkan driver can name: on
#                                 KGSL Turnip does not advertise VK_EXT_physical_device_drm, so the major/minor match
#                                 never answers and every EGL display made from /dev/dri/renderD128 fell back to
#                                 llvmpipe (and Chrome's gbm_bo_import with it)
# coherent-write.patch is not applied: it added a hook for XDesk's private video artifact, which no longer exists
# (linux/chrome-zink/external-video/README.md), and the r2 source does that direct copy itself (tva_bridge.c,
# tva_direct_copy_plane).
#
# Run in an arm64 Ubuntu 26.04 container (the distribution lfdevs' resolute tarball is for): build-system-gl.sh OUT
# writes OUT/mesa-for-android-container_<release>-<revision>_ubuntu_resolute_arm64.tar.gz and OUT/sha256sums.txt.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
patchdir=$src/../chrome-zink/external-video
out=$1

# The upstream build this rebuilds, and this rebuild's own name (what xdesk-gpu's MESA_ID/MESA_URL name)
SOURCE=b84f02a4514983ea9b2d96971cde72720c377320
RELEASE=27.0.0-devel-20261025-r2
REVISION=xdesk7
name=mesa-for-android-container_${RELEASE}-${REVISION}_ubuntu_resolute_arm64
patches="zink-window-blits zink-cubemap-cfg zink-cube-sampler-bind va-bridge-screen-x11 va-bridge-x11-no-backend
         zink-dmabuf-semaphore-guard zink-timestamp-without-the-gpu turnip-external-semaphore-fd
         zink-kms-handle-without-prime va-bridge-ahb-rgb va-bridge-ahb-nv12 va-bridge-derive-image zink-ahb-import
         zink-drirc-chromium zink-pdev-without-drm-props"

export DEBIAN_FRONTEND=noninteractive
# lfdevs' build job installs exactly this and nothing else: the dependencies of Ubuntu's own mesa, git, ccache,
# libxfixes-dev and libarchive-dev. A different set builds a different tarball.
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
[ "$(git rev-parse HEAD)" = "$SOURCE" ] || { echo "build-system-gl.sh: not the source commit $SOURCE" >&2; exit 1; }
[ "$(sed -n '1p' VERSION)" = 27.0.0-devel ] || { echo "build-system-gl.sh: VERSION is not 27.0.0-devel" >&2; exit 1; }

for p in $patches; do
    git apply "$patchdir/$p.patch" || { echo "build-system-gl.sh: $p.patch does not apply to $SOURCE" >&2; exit 1; }
    echo "applied $p"
done

# lfdevs' options, unchanged (their build.yml, job ubuntu-resolute): freedreno+turnip for the phone's GPU, zink for the
# desktop's GL, gallium-VA with the termux-va bridge, glvnd, GLX over DRI. llvmpipe is what VK_ICD-less programs fall
# back to; virgl is what a VM session draws with.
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
ninja -C build/

# Installed to a directory and tarred from it, as lfdevs do (DESTDIR + "tar -C dir ."): the tarball is unpacked over /
mkdir -p "$out"
DESTDIR=$PWD/install meson install -C build/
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
