#!/bin/sh
# Our Mesa tarball against the file list it must have: check-mesa-filelist.sh TARBALL LINUX/HWVIDEO/MESA-FILELIST.TXT
#
# The list is lfdevs' (mesa-filelist.txt: type, path, symlink target, one per line, relative and sorted) with the one
# symlink of ours in it (dri/kgsl_drv_video.so): our build changes code, not what else is installed. A difference is
# either a build that is not the one xdesx-gpu was tested with or a source/option change - look, and only then update
# the list, saying why.
# Needs GNU find (-printf): run in the build's Ubuntu container, not on a Mac.
set -eu
tar=$1
expected=$2
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
tar -xzf "$tar" -C "$d"
(cd "$d" && find . -mindepth 1 -printf '%y\t%P\t%l\n' | LC_ALL=C sort) > "$d.actual"
grep -v '^#' "$expected" | sed '/^$/d' | LC_ALL=C sort > "$d.expected"
if diff -u "$d.expected" "$d.actual"; then
    echo "check-mesa-filelist: $(wc -l < "$d.actual") entries, the list lfdevs' r2 tarball has"
    exit 0
fi
echo "check-mesa-filelist: the build does not install what lfdevs' tarball does (above: theirs -, ours +)" >&2
exit 1
