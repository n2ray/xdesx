#!/bin/sh
# Build the isolated Chrome experiment into a separate directory.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$src"/../*.cc "$src"/../frames.h "$src"/../build.sh "$tmp"
patch -s -d "$tmp" -p1 < "$src/video-interop.patch"
# Link the allocator/registry into the existing DRI3 library. Both facades must
# share its fd identity table regardless of which one is loaded first.
sed 's/"$src\/dri3.cc" -lxcb/"$src\/dri3.cc" "$src\/shared-image.cc" -lvulkan -lxcb/' "$src/../build.sh" > "$tmp/build.sh"
cp "$src/shared-image.cc" "$tmp"
glslc --target-env=vulkan1.1 -O "$src/nv12.comp" -o "$tmp/nv12.spv"
python3 - "$tmp" <<'PYTHON'
from pathlib import Path
import struct
import sys
directory = Path(sys.argv[1])
words = struct.iter_unpack("<I", (directory / "nv12.spv").read_bytes())
(directory / "nv12-shader.h").write_text(
    "static const uint32_t shader[] = {" + ",".join(hex(word) for word, in words) + "};\n"
)
PYTHON
sh "$tmp/build.sh" "$out"
