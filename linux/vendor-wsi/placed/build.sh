#!/bin/sh
# Build the glibc layer against the same pinned Vulkan headers as the desktop WSI.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
headers=$1
dest=$2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
curl -fsSL --retry 3 https://raw.githubusercontent.com/wallentx/DroidDeck/416142a3ec6e29dbeb0595f2d4175a28de191470/tools/hybris/patches/0003-placed-memory-layer.patch -o upstream.patch
echo '680baf1d4088c88680b278361adc0852309b13be8898ab5cf52b1a55db4cc996  upstream.patch' | sha256sum -c -
git apply --include='hybris/vulkan/placed/*' --include=LICENSE.placed-memory upstream.patch
git apply "$src/qualcomm.patch"
mkdir -p "$dest"
# Match the guest toolchain. Vulkan pNext chains carry heterogeneous structures.
# GCC must preserve type-punned writes while forwarding the copied chain.
docker run --rm -v "$work/hybris/vulkan/placed:/source:ro" -v "$src:/local:ro" \
    -v "$headers:/headers:ro" ubuntu:26.04 sh -ec '
        apt-get update -qq >&2
        apt-get install -y --no-install-recommends gcc libc6-dev >&2
        gcc -std=gnu11 -O2 -fno-strict-aliasing -fPIC -fvisibility=hidden -shared \
            -I/headers -I/local /source/placed_layer.c -ldl -lpthread -o /tmp/placed.so
        cat /tmp/placed.so
    ' > "$dest/libxdesx-wine-placed.so"

sed -e 's/VK_LAYER_DROIDDECK_placed_memory/VK_LAYER_XDESX_wine_placed/g' \
    -e 's/libVkLayer_DROIDDECK_placed_memory.so/libxdesx-wine-placed.so/g' \
    hybris/vulkan/placed/VkLayer_DROIDDECK_placed_memory.json > "$dest/xdesx-wine-placed.json"
cp LICENSE.placed-memory "$dest/"
