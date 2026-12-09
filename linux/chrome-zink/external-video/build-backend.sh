#!/bin/sh
# The phone's VA-API driver: one Mesa build (lfdevs' termux-va fork) whose gallium-VA target decodes on MediaCodec.
#
# The artifact this makes is the GPU bundle's video/ directory, and it holds one file:
#   backend/termuxva_drv_video.so
# Nothing else is per-application any more: DRI3 BuffersFromPixmap is the X server's (lorie/tod-glamor.c), and the
# DSO libva opens is xdesk-core's, installed system-wide by linux/hwvideo (a facade that opens this one RTLD_LOCAL).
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
    "$src/va-bridge-ahb-rgb.patch" "$src/va-bridge-ahb-nv12.patch" "$src/zink-ahb-import.patch" "$src/zink-drirc-chromium.patch"
meson setup out -Dplatforms=x11,wayland -Dgallium-drivers=freedreno,zink \
    -Dfreedreno-kmds=kgsl -Dgallium-va=enabled -Dtermux-va-bridge=enabled \
    -Dtermux-va-wayland-shim=enabled -Dvideo-codecs=all -Dvulkan-drivers= \
    -Dllvm=disabled -Dbuildtype=release -Dglx=dri -Degl=disabled \
    -Dgles1=disabled -Dgles2=disabled -Dopengl=true
target=src/gallium/targets/dri/libgallium-27.0.0-devel.so
ninja -C out "$target"
install -D -s -m 755 "out/$target" "$out/backend/termuxva_drv_video.so"
