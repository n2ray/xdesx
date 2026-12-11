#!/bin/sh
# Run on a native ARM64 Ubuntu builder. The output contains redistributable guest code.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$(realpath -m "$1")
compute_dir=$(realpath -m "${2:-.}")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
fetch() { curl -fsSL --retry 3 "$1" -o "$2"; }
fetch https://github.com/taowen/libhybris/releases/download/arlinux-linux-hybris-debug/capsule-05d56461ba19cab6af72c738cfe2df413954debb395802ebedc8913a27dd63e3-000.zst.part bridge.zst
echo '05d56461ba19cab6af72c738cfe2df413954debb395802ebedc8913a27dd63e3  bridge.zst' | sha256sum -c -
mkdir -p runtime/deps wsi vh
if [ "$#" -gt 1 ]; then
 cp "$compute_dir/libxdesx-compute-fix.so" "$compute_dir/LICENSE.spirv-tools" runtime/
else
 sh "$src/build-compute.sh" "$work/runtime"
fi
tar --zstd -xf bridge.zst framework/build/linux/libhybris/install/usr/lib/hybris
mv framework/build/linux/libhybris/install/usr/lib/hybris runtime/
for lib in runtime/hybris/*.so*; do
 name=${lib##*/}
 case "$name" in libvulkan*|libEGL*|libGLES*|libOpenCL*) continue;; esac
 ln -s "../hybris/$name" "runtime/deps/$name"
done
# Minimal Ubuntu has the Wayland client, but hybris also links the server library.
cp -L /usr/lib/aarch64-linux-gnu/libwayland-server.so.0 runtime/deps/
cp /usr/share/doc/libwayland-server0/copyright runtime/LICENSE.wayland
tar --zstd -xf "$src/wsi-source.tar.zst" -C wsi
(cd wsi && git apply "$src/window-system-integration.patch" "$src/compute-dispatch.patch" "$src/frame-cap.patch" "$src/vendor-extension-mask.patch")
cp "$src/compute-dispatch.inc" "$src/bitfield-lower.inc" wsi/layer/
cc -std=gnu11 -Wall -Wextra -Werror -O2 "$src/probes/vendor-present.c" -lvulkan -lX11 -o runtime/vendor-present
cp "$src/xdesx-ahb.inc" wsi/wsi/x11/
fetch https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/8d6039a headers.tgz
tar xf headers.tgz -C vh --strip-components=1
sh "$src/placed/build.sh" "$work/vh/include" "$work/runtime/placed"
cmake -S wsi -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DVULKAN_CXX_INCLUDE="$work/vh/include" \
 -DBUILD_WSI_X11=ON -DBUILD_WSI_WAYLAND=OFF -DBUILD_WSI_DISPLAY=OFF -DBUILD_WSI_HEADLESS=OFF \
 -DSELECT_EXTERNAL_ALLOCATOR=dma_buf_heaps -DWSIALLOC_MEMORY_HEAP_NAME=system -DKERNEL_HEADER_DIR=/usr/include
cmake --build build --parallel 3
cp build/libVkLayer_window_system_integration.so runtime/
cp wsi/LICENSE runtime/LICENSE.wsi
# Steam replaces LD_LIBRARY_PATH when launching a game.
for lib in runtime/hybris/*.so*; do
 [ -f "$lib" ] && [ ! -L "$lib" ] || continue
 old=$(patchelf --print-rpath "$lib")
 patchelf --set-rpath '$ORIGIN/../deps'"${old:+:$old}" "$lib"
done
dest=XDESX_GPU_BUNDLE_DIRECTORY
sed -E "s@(\"library_path\"[[:space:]]*:[[:space:]]*)\"[^\"]+\"@\\1\"$dest/libVkLayer_window_system_integration.so\"@" build/VkLayer_window_system_integration.json >runtime/VkLayer_window_system_integration.json
python3 - "$dest" <<'PYLAYER'
import json, sys
from pathlib import Path
root = Path("runtime")
layer = json.loads((root / "VkLayer_window_system_integration.json").read_text())
layer["layer"]["enable_environment"] = {"VK_DRIVER_FILES": sys.argv[1] + "/vendor.json"}
(root / "xdesx-vendor-wsi.json").write_text(json.dumps(layer) + "\n")
PYLAYER
mkdir runtime/probe-layers
ln -s ../xdesx-vendor-wsi.json runtime/probe-layers/xdesx-vendor-wsi.json
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"%s/hybris/libhybris-vulkan-icd.so.0","api_version":"1.3.0"}}\n' "$dest" >runtime/vendor.json
ldd runtime/libVkLayer_window_system_integration.so | tee dependencies
ldd runtime/hybris/libhybris-vulkan-icd.so.0 | tee -a dependencies
! grep -q 'not found' dependencies || exit 1
mkdir -p "$(dirname "$out")"
tar czf "$out" -C runtime .
