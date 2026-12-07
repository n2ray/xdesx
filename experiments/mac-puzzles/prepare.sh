#!/bin/bash
# Stage the optional Mac app inside a standalone xdesx build.
set -euo pipefail
root=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$root/../.." && pwd)
work="$repo/build/puzzles"
stage="$repo/lorie-app/build/puzzles"
mkdir -p "$work" "$stage/assets" "$stage/jniLibs/arm64-v8a"
rev=5fc19ef6381ac4db72797f8b06249dcf9f3b5575
fetch() {
    local url="$1" dst="$2" digest="$3"
    if [[ ! -f "$dst" ]]; then curl -fLsS "$url" -o "$dst.part"; mv "$dst.part" "$dst"; fi
    echo "$digest  $dst" | shasum -a 256 -c -
}
fetch "https://codeload.github.com/K1rAQu/CyPort-Android/tar.gz/$rev" "$work/cyport.tgz" c35f8d4ddfbf3caaf03fe30685795dac92ff39cc67e236044ad871c3c785f68c
fetch "https://www.chiark.greenend.org.uk/~sgtatham/puzzles/Puzzles.dmg" "$work/Puzzles.dmg" 095c39159a7a657017a0b63b0b68197b80bd1192c7288a7272c7082666883fc1
export CYPORT="$work/CyPort-Android-$rev"
tar -xzf "$work/cyport.tgz" -C "$work"
7zz x -y "-o$work/distribution" "$work/Puzzles.dmg" >/dev/null
app="$work/distribution/Simon Tatham's Puzzle Collection/Puzzles.app"
echo "761fd5d6a550c256912bd935a6922df3577fe3b740c333a7b62156f6df60901c  $app/Contents/MacOS/Puzzles" | shasum -a 256 -c -
"$root/build-native.sh" "$work/objects"
stripbin=$(find "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt" -name llvm-strip | head -1)
"$stripbin" --strip-unneeded "$work/objects/libpuzzles_host.so" -o "$stage/jniLibs/arm64-v8a/libpuzzles_host.so"
cp -R "$app" "$stage/assets/"
mkdir -p "$stage/assets/licenses/mac-puzzles"
cp "$CYPORT/LICENSE" "$stage/assets/licenses/mac-puzzles/CyPort.txt"
