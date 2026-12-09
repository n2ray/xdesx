#!/bin/sh
# Build vendor-ahb-probe on the phone, in whatever directory this script and its sources live in (~/cbt).
#
#   sh build-vendor-ahb-probe.sh [output]
#
# The image ships libvulkan1 but not libvulkan-dev, so /usr/include/vulkan does not exist. The four Khronos headers
# (Apache-2.0, vulkan.h vulkan_core.h vulkan_android.h vk_platform.h) are expected in ./inc/vulkan; libvulkan-dev
# would install the same files under /usr/include and then VULKAN_INCLUDE=/usr/include works too.
set -eu
directory=$(cd "$(dirname "$0")" && pwd)
output=${1:-$directory/ahb-probe}
include=${VULKAN_INCLUDE:-$directory/inc}
if [ ! -f "$include/vulkan/vulkan.h" ]; then
	printf 'no Vulkan headers in %s/vulkan (set VULKAN_INCLUDE to the directory holding vulkan/)\n' "$include" >&2
	exit 1
fi
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 \
	-I "$directory" -I "$include" \
	-o "$output" "$directory/vendor-ahb-probe.c" -l:libvulkan.so.1
printf 'built %s\n' "$output"
