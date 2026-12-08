#!/bin/sh
# What the Mesa tarball xdesk-gpu installs needs from the system, as packages: mesa-needs-packages.sh TARBALL [OUT]
#
# The tarball is `meson install`'s output, not a package: dpkg knows nothing about what is in it, so a system that gets
# it through xdesk-gpu gets none of the libraries it links against either. The phone ran every GL client against a
# libgallium-27.0.0-devel.so that NEEDs libLLVM.so.22.1 with only libllvm21 installed, and all of them failed
# ("couldn't get an RGB, Double-buffered visual"); the fix is not an install by hand but xdesk-core's Depends, and this
# script is what names what belongs in it:
#
#   every ELF file in the tarball -> its DT_NEEDED sonames -> the ones the tarball does not carry itself -> dpkg -S
#
# It has to run where the tarball was built, in the container that has the build's dependencies installed: that is
# where dpkg -S can name the package behind each soname (linux/hwvideo/build-system-gl.sh runs it there, and writes
# OUT next to the tarball; linux-apt.yml's packages job fails when xdesk-core's Depends is missing one of them).
#
# Prints the packages, sorted, one per line; writes them to OUT when given. A soname no package in this container
# provides is an error: the answer would be a list that is quietly short, which is the bug this exists to end.
set -eu
tar=$1
out=${2:-}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir -p "$work/root"
tar -xzf "$tar" -C "$work/root"

# The sonames the tarball does not carry, one per line
python3 - "$work/root" > "$work/needed" <<'PY'
import os, struct, sys

def needed(path):
    """DT_NEEDED of an ELF file, or None when it is not one (both ends are read: this runs on arm64, but a build
    host is not the only place it is useful)."""
    with open(path, 'rb') as f:
        data = f.read()
    if data[:4] != b'\x7fELF':
        return None
    wide = data[4] == 2
    order = '<' if data[5] == 1 else '>'
    if wide:
        shoff, = struct.unpack_from(order + 'Q', data, 0x28)
        shentsize, shnum, _ = struct.unpack_from(order + 'HHH', data, 0x3a)
        fmt = order + 'IIQQQQIIQQ'
    else:
        shoff, = struct.unpack_from(order + 'I', data, 0x20)
        shentsize, shnum, _ = struct.unpack_from(order + 'HHH', data, 0x2e)
        fmt = order + 'IIIIIIIIII'
    sections = [struct.unpack_from(fmt, data, shoff + i * shentsize) for i in range(shnum)]
    names = []
    for section in sections:
        if section[1] != 6:          # SHT_DYNAMIC
            continue
        offset, size, strtab = section[4], section[5], sections[section[6]][4]
        for at in range(offset, offset + size, 16 if wide else 8):
            tag, value = struct.unpack_from(order + ('qQ' if wide else 'iI'), data, at)
            if tag == 0:             # DT_NULL
                break
            if tag == 1:             # DT_NEEDED
                names.append(data[strtab + value:data.index(b'\0', strtab + value)].decode())
    return names

root = sys.argv[1]
carried, needs = set(), set()
for path, dirs, files in os.walk(root):
    for name in dirs + files:
        carried.add(name)            # a symlink (libgbm.so.1 -> libgbm.so.1.0.0) carries its name too
    for name in files:
        full = os.path.join(path, name)
        if os.path.islink(full):
            continue
        for soname in needed(full) or ():
            needs.add(soname)
for soname in sorted(needs - carried):
    print(soname)
PY

packages=
missing=
while IFS= read -r soname; do
    # A soname is a path's last component, wherever the package keeps it (/usr/lib/llvm-22/lib/libLLVM.so.22.1), and
    # the question is which package owns it: dpkg -S matches the pattern against the file list.
    owners=$(dpkg -S "*/$soname" 2>/dev/null | sed -n 's/^\([a-z0-9][a-z0-9+.-]*\)\(:[a-z0-9-]*\)\{0,1\}: .*/\1/p' | sort -u) || true
    [ -n "$owners" ] || { missing="$missing $soname"; continue; }
    # The unversioned symlink belongs to -dev packages and the soname'd file to the runtime one; when both answer,
    # the runtime package is the one a system that runs the tarball needs.
    runtime=$(echo "$owners" | grep -v -- '-dev$' || true)
    [ -n "$runtime" ] && owners=$runtime
    packages="$packages $owners"
done < "$work/needed"

if [ -n "$missing" ]; then
    echo "mesa-needs-packages.sh: no package in this container provides:$missing" >&2
    echo "mesa-needs-packages.sh: run this where the tarball was built (its dependencies installed)" >&2
    exit 1
fi

packages=$(echo $packages | tr ' ' '\n' | sed '/^$/d' | sort -u)
[ -n "$packages" ] || { echo "mesa-needs-packages.sh: the tarball needs nothing outside itself" >&2; exit 1; }
[ -z "$out" ] || printf '%s\n' "$packages" > "$out"
printf '%s\n' "$packages"
