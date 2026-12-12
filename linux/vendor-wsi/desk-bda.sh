#!/bin/bash
# From the desktop terminal: bash desk-bda.sh
# To prepare the executable on another arm64 Ubuntu machine: bash desk-bda.sh build
set -eu
cd "$(dirname "$0")"
build() {
    command -v cc >/dev/null && command -v glslangValidator >/dev/null && [ -f /usr/include/vulkan/vulkan.h ] ||
        { echo "NOTAPPLIED: build on arm64 Ubuntu with gcc libc6-dev libvulkan-dev glslang-tools, or copy the prebuilt bda-probe"; exit 2; }
    tmp=$(mktemp -d ./.bda.XXXXXX)
    trap 'rm -rf "$tmp"' EXIT
    glslangValidator -V --target-env vulkan1.2 --vn ssbo_code -o "$tmp/ssbo.h" probes/bda.comp
    glslangValidator -V --target-env vulkan1.2 -DADDRESS --vn address_code -o "$tmp/address.h" probes/bda.comp
    cc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$tmp" probes/bda.c -l:libvulkan.so.1 -o "$tmp/bda-probe"
    mv "$tmp/bda-probe" bda-probe
}
if [ "${1:-}" = build ]; then build; exit 0; fi
out=$(mktemp -d "$PWD/bda-results.XXXXXX")
echo "logs: $out"
if [ ! -x ./bda-probe ]; then
    bash ./desk-bda.sh build >"$out/build.log" 2>&1 || { cat "$out/build.log"; echo NOTAPPLIED; exit 2; }
fi
unset DISPLAY WAYLAND_DISPLAY VK_INSTANCE_LAYERS XDESK_WINE_PLACED XDESK_PLACED_BLOB_TYPES
export XDESK_GPU_DIAGNOSTICS=1
vendor=${XDESK_VENDOR_VULKAN:-0}
launcher=/usr/local/bin/xdesx-wine-vulkan
if [ "$vendor" = 1 ]; then
    [ -x "$launcher" ] && [ -r "${XDESK_GPU_DIR:-}/placed/xdesx-wine-placed.json" ] &&
        [ "${VK_DRIVER_FILES:-}" = "$XDESK_GPU_DIR/vendor.json" ] ||
        { echo "NOTAPPLIED: vendor environment incomplete" | tee "$out/summary"; exit 2; }
fi
status=0
run() {
    local layer=$1 mode=$2 type=$3 log="$out/$1-$2-$3.log" rc=0 verdict
    set -- ./bda-probe "$layer" "$mode" "$type"
    if [ "$layer" = placed ]; then set -- "$launcher" "$@"; fi
    timeout -k 5 60 "$@" >"$log" 2>&1 || rc=$?
    if [ "$rc" = 124 ] || [ "$rc" = 137 ]; then verdict=TIMEOUT
    elif [ "$rc" -gt 128 ]; then verdict=CRASH
    elif [ "$rc" = 4 ]; then verdict=LOST
    elif [ "$rc" = 5 ]; then verdict=ERROR
    elif [ "$rc" = 3 ]; then verdict=MISMATCH
    elif [ "$rc" != 0 ] || ! grep -q '^VERIFIED ' "$log"; then verdict=NOTAPPLIED
    elif [ "$layer" = placed ] && ! awk -v t="$type" '
        /^DD_PLACED device active backend=android-blob/ {active=1}
        /^DD_PLACED blob / && $4=="type=" t {blob=1}
        /^target bound$/ {bound=1; exit}
        END {exit !(active && blob && bound)}' "$log"; then verdict=NOTAPPLIED
    elif [ "$layer" = direct ] && grep -q 'DD_PLACED device active' "$log"; then verdict=NOTAPPLIED
    else verdict=ALIVE
    fi
    printf '%-7s %-8s type=%s %s (exit %d)\n' "$layer" "$mode" "$type" "$verdict" "$rc" | tee -a "$out/summary"
    case "$verdict" in ALIVE) ;; NOTAPPLIED) [ "$status" = 0 ] && status=2 || :;; *) status=1;; esac
}
if [ "$vendor" = 1 ]; then
    # Adreno 830 reports 0x41 for native buffers and 0x12 for imported AHBs.
    # The probe checks each requested type against the actual buffer requirements.
    for layer in direct placed; do
        types="0 6"
        if [ "$layer" = placed ]; then types="1 4"; fi
        for t in $types; do
            for mode in ssbo flag address; do run "$layer" "$mode" "$t"; done
        done
    done
else
    echo "Control only: no vendor session, no AHB comparison" | tee -a "$out/summary"
    for mode in ssbo flag address; do run direct "$mode" auto; done
fi
exit "$status"
