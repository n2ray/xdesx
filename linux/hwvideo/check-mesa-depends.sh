#!/bin/sh
# xdesx-core's Depends against what the Mesa tarball needs: check-mesa-depends.sh PACKAGES CONTROL
#
# PACKAGES is what linux/hwvideo/mesa-needs-packages.sh derived from the tarball xdesx-gpu installs (the system-mesa
# job writes it into the artifact as packages.txt); CONTROL is xdesx-core's DEBIAN/control. The tarball is not a
# package, so its dependencies only arrive with xdesx-core: a package missing from its Depends is a library missing on
# the phone after an upgrade, and every GL client failing at the next login (libLLVM.so.22.1, xdesx-core 19, 2026-12-08).
set -eu
packages=$1
control=$2
depends=$(sed -n 's/^Depends: //p' "$control")
[ -n "$depends" ] || { echo "check-mesa-depends.sh: no Depends: line in $control" >&2; exit 1; }
# A field's entries are comma-separated, an entry may carry a version and a profile suffix
have=$(printf '%s\n' "$depends" | tr ',' '\n' | sed 's/|.*//; s/(.*//; s/\[.*//; s/ //g')

missing=0
while IFS= read -r package; do
    [ -n "$package" ] || continue
    if printf '%s\n' "$have" | grep -qx -- "$package"; then
        echo "ok: xdesx-core Depends on $package"
    else
        echo "FAIL: xdesx-core does not Depend on $package, which the Mesa tarball needs" >&2
        missing=1
    fi
done < "$packages"

[ "$missing" = 0 ] || {
    echo "check-mesa-depends.sh: add them to Depends in $control (raise its Version), or the phone gets a Mesa it cannot load" >&2
    exit 1
}
