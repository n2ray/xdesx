#!/bin/sh
# Round 132 - build the 32-bit diagnostic DXVK v3.1.1 (d3d11.dll + dxgi.dll) in the Lima VM.
#
# Run it inside the VM, as the lima user:
#     limactl shell mesa2604
#     sh ~/r132/build.sh
#
# Everything happens under ~/r132. The patch is applied to a copy of a pristine v3.1.1 checkout
# whose .git is left behind: meson's vcs_tag then falls back to 'v3.1.1-xdesx-diag', which is what
# "DXVK: " prints and what the desk script on the phone checks for (a tree with .git would print
# the tag plus "-dirty" instead, and the desk script would call the step a mismatch).
set -eu

work=${WORK:-$HOME/r132}
src=${SRC:-$work/dxvk-src}
patch_file=${PATCH:-$work/idle-retire.patch}
tree=$work/tree
out=$work/out

# 0. the toolchain, once per VM (Ubuntu 26.04 aarch64 host, i686 mingw target):
#      sudo apt-get install -y g++-mingw-w64-i686 meson ninja-build glslang-tools git patch rsync
#    mesa2604 already carries meson 1.10.1, ninja 1.13.2, glslangValidator and g++-mingw-w64-i686
#    (GCC 13-win32); rsync and patch came with the image.

# 1. a pristine checkout of the tag, submodules included (Vulkan-Headers, SPIR-V-Headers,
#    dxbc-spirv, libdisplay-info - the win32 build needs all four)
if [ ! -d "$src/.git" ]; then
    git clone --branch v3.1.1 --depth 1 --recurse-submodules --shallow-submodules \
        https://github.com/doitsujin/dxvk "$src"
fi
printf 'source commit %s\n' "$(git -C "$src" rev-parse HEAD)"

# 2. the tree that is actually built: the same sources without .git, and without a previous build
rsync -a --delete --exclude .git "$src/" "$tree/"

# 3. the one diagnostic change
( cd "$tree" && patch -p1 < "$patch_file" )

# 4. configure and build. build-win32.txt is DXVK's own i686 cross file (i686-w64-mingw32-*), which
#    also sets needs_exe_wrapper; the target is windows/x86. Only the DLLs the game loads are built.
meson setup "$tree/build32" "$tree" --cross-file "$tree/build-win32.txt" \
    --buildtype release --strip \
    -Denable_d3d8=false -Denable_d3d9=false -Denable_d3d10=false
ninja -C "$tree/build32"

# 5. the two DLLs, stripped, plus the hashes the desk script's staging check compares against
mkdir -p "$out"
for f in d3d11 dxgi; do
    dll=$(find "$tree/build32" -name "$f.dll" -type f | head -1)
    i686-w64-mingw32-strip --strip-unneeded "$dll"
    cp -f "$dll" "$out/$f.dll"
done
sha256sum "$out/d3d11.dll" "$out/dxgi.dll"
file "$out/d3d11.dll" "$out/dxgi.dll"
