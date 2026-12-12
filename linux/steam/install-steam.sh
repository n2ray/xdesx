#!/bin/sh
# Steam on xdesx's built-in Ubuntu, in one go: the steps of docs/steam.md, run in order.
#
#   curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/linux/steam/install-steam.sh | sh
#   curl -fsSL .../install-steam.sh | sh -s -- --proton     # also DroidDeck-Proton
#
# Run it in the xdesx Ubuntu desktop terminal as your normal account (not root); it asks for sudo only for
# packages and the FEX path. It can be run again: whatever is already in place is kept. Afterwards start Steam
# with `xdesx-steam` (or from the menu: Steam (xdesx)).
set -eu

proton=0
for arg in "$@"; do
    case "$arg" in
        --proton) proton=1 ;;
        *) echo "usage: install-steam.sh [--proton]" >&2; exit 2 ;;
    esac
done
[ "$(id -u)" -ne 0 ] || { echo "Run this as your normal account, not as root (it uses sudo where needed)." >&2; exit 1; }
[ "$(uname -m)" = aarch64 ] || { echo "This is for xdesx's arm64 Ubuntu." >&2; exit 1; }

# Pinned downloads (docs/steam.md has the same values; Valve renames the ZIP when it updates it). One kind of check:
# sha256sum, which every Ubuntu has, computed from the files these URLs serve on 2026-12-12.
FEX_URL='https://rootfs.fex-emu.gg/Ubuntu_24_04/2026-08-11/Ubuntu_24_04.sqsh'
FEX_SHA256='2854b06d3ff1b8f6e526135bfb6dd5b7b30ab3ab73e79ae933a3d9fed959a178'
STEAM_URL='https://client-update.steamstatic.com/bins_linuxarm64_linuxarm64.zip.c13c3c67a90a36b03e371fa4604e85c799513b69'
STEAM_SHA256='3facfd9bd9f046bdeb3e0765e031df4cc7d2b1237dba9d807e443cdb1bde6634'
PROTON_BASE='https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2'
PROTON_NAME='DroidDeck-Proton-11-14.2-aarch64'
PROTON_SHA256='13902d56c8fc906ed99f43b2144e9075da7fb40bd46fedf01eb92111c4b20173'

work="$HOME/Downloads/xdesx-steam"
rootfs="$HOME/.local/share/fex-rootfs/Ubuntu_24_04"
steam="$HOME/.local/share/Steam"
say() { printf '\n== %s\n' "$*"; }
fetch() { curl -fL --retry 3 -C - -o "$2" "$1"; }

say "1/4 Ubuntu packages"
sudo apt-get update
# Exactly what the ARM64 client's own binaries need and this image does not ship: the sonames the ELFs
# Valve installs link against, and the libraries they load by name (linux/check/steam-check.sh re-runs
# that scan; lsof: the client finds which process owns its webhelper's loopback socket with /usr/bin/lsof). libnss3/libnspr4: libcef.so links them, so steamwebhelper cannot even load the browser
# helper's library without them. libsdl2: gldriverquery links it, and the update window runs on SDL.
# libgtk2.0-0t64: steamui.so and vgui2_s.so load GTK 2 by name for the menus and the tray icon.
# libnm0: steamclient.so's network state. libibus-1.0-5, libopenal1, libva2: linked by steamwebhelper,
# libaudio/libmiles and the video paths. The pressure-vessel runtime and Proton bring their own /usr.
sudo apt-get install -y ca-certificates curl libarchive-tools squashfs-tools \
    libibus-1.0-5 libopenal1 libva2 libgtk2.0-0t64 libnm0 libnspr4 libnss3 libsdl2-2.0-0 lsof
mkdir -p "$work"
cd "$work"

say "2/4 FEX libraries (x86-64 and i386)"
if [ -d /usr/share/guestos/fex-mesa/usr/lib/i386-linux-gnu ] && [ -d /usr/share/guestos/fex-mesa/usr/lib/x86_64-linux-gnu ]; then
    echo "already installed"
else
    if [ ! -d "$rootfs/usr/lib/x86_64-linux-gnu" ] || [ ! -d "$rootfs/usr/lib/i386-linux-gnu" ]; then
        fetch "$FEX_URL" Ubuntu_24_04.sqsh
        printf '%s  %s\n' "$FEX_SHA256" Ubuntu_24_04.sqsh | sha256sum -c - >/dev/null ||
            { echo "FEX image checksum mismatch: delete $work/Ubuntu_24_04.sqsh and retry" >&2; exit 1; }
        rm -rf "$rootfs.partial"
        mkdir -p "$(dirname "$rootfs")"
        unsquashfs -no-xattrs -d "$rootfs.partial" Ubuntu_24_04.sqsh >/dev/null
        rm -rf "$rootfs"
        mv "$rootfs.partial" "$rootfs"
    fi
    sudo mkdir -p /usr/share/guestos
    sudo ln -sfnT "$rootfs" /usr/share/guestos/fex-mesa
fi

say "3/4 Steam (ARM64 client)"
if [ -x "$steam/steamrtarm64/steam" ]; then
    echo "already installed (Steam updates itself)"
else
    fetch "$STEAM_URL" steam-arm64.zip
    printf '%s  %s\n' "$STEAM_SHA256" steam-arm64.zip | sha256sum -c - >/dev/null ||
        { echo "Steam ZIP checksum mismatch: Valve may have updated it; see docs/steam.md" >&2; exit 1; }
    mkdir -p "$steam/package" "$HOME/.steam"
    bsdtar -xf steam-arm64.zip -C "$steam" -s ',\\,/,g'
    chmod +x "$steam/steamrtarm64/steam"
    printf 'publicbeta\n' > "$steam/package/beta"
fi
mkdir -p "$HOME/.steam"
for link in root steam; do
    [ -e "$HOME/.steam/$link" ] || ln -sT "$steam" "$HOME/.steam/$link"
done
[ -L "$HOME/.steam/sdkarm64" ] || ln -sT "$steam/linuxarm64" "$HOME/.steam/sdkarm64"

# The launch block of docs/steam.md as a command and a menu entry, so nobody has to paste it again
mkdir -p "$HOME/.local/bin" "$HOME/.local/share/applications"
cat > "$HOME/.local/bin/xdesx-steam" <<'EOF'
#!/bin/sh
# Starts Steam the way docs/steam.md does (written by linux/steam/install-steam.sh)
cd "$HOME/.local/share/Steam" || exit 1
unset SDL_DYNAMIC_API
export FEX_ENV="LD_LIBRARY_PATH=/usr/share/guestos/fex-mesa/usr/lib/x86_64-linux-gnu:/usr/share/guestos/fex-mesa/usr/lib/i386-linux-gnu"
export LD_LIBRARY_PATH="$PWD/steamrtarm64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec /usr/local/bin/xdesx-wine-vulkan "$PWD/steamrtarm64/steam" "$@"
EOF
chmod +x "$HOME/.local/bin/xdesx-steam"
cat > "$HOME/.local/share/applications/xdesx-steam.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Steam (xdesx)
Comment=Valve Steam, ARM64 client with FEX
Exec=$HOME/.local/bin/xdesx-steam
Icon=steam
Terminal=false
Categories=Game;
EOF

if [ "$proton" -eq 1 ]; then
    say "4/4 DroidDeck-Proton"
    tools="$steam/compatibilitytools.d"
    if [ -f "$tools/DroidDeck-Proton 11-14.2/compatibilitytool.vdf" ]; then
        echo "already installed"
    else
        if pgrep -x steam >/dev/null 2>&1; then echo "Exit Steam first (Steam → Exit), then run this again with --proton." >&2; exit 1; fi
        fetch "$PROTON_BASE/$PROTON_NAME.tar.gz" "$PROTON_NAME.tar.gz"
        printf '%s  %s\n' "$PROTON_SHA256" "$PROTON_NAME.tar.gz" | sha256sum -c - >/dev/null ||
            { echo "DroidDeck-Proton checksum mismatch: delete $work/$PROTON_NAME.tar.gz and retry" >&2; exit 1; }
        mkdir -p "$tools"
        tar -xzf "$PROTON_NAME.tar.gz" -C "$tools"
        test -f "$tools/DroidDeck-Proton 11-14.2/compatibilitytool.vdf"
    fi
else
    say "4/4 DroidDeck-Proton: skipped (run again with --proton to add it)"
fi

say "Done"
echo "Start Steam with: xdesx-steam   (or the menu entry \"Steam (xdesx)\")."
echo "The first start downloads the rest of the client; then sign in."
echo "The downloads stay in $work; delete that folder to free the space."
