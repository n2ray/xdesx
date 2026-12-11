#!/bin/bash
# Stage official DXVK releases for the version ladder: download, take the x32 d3d11.dll/dxgi.dll, copy
# them to the guest as $ROOT/dxvk-<version>/ and write $ROOT/versions.txt (name, size, sha256) there.
#
# Runs on the Mac. The guest is the phone's X11 session, reachable over its own sshd; nothing here needs
# adb. The game only ever reads the copies, so staging a version is not the same as placing it - that is
# desk.sh's step.
#
#   ./dxvk-releases.sh 2.6.2 2.7 2.7.1 3.0 3.0.1 3.0.2 3.1 3.1.1
#
# Overrides: ROOT (guest directory, ~/cbt/r116), SSH_TARGET (xdesk@127.0.0.1), SSH_PORT (18223),
# SSH_KEY (~/.ssh/xdesk_guest_claude), DL_DIR (tarball cache, ./dxvk-dl).
set -u

root=${ROOT:-}
target=${SSH_TARGET:-xdesk@127.0.0.1}
port=${SSH_PORT:-18223}
key=${SSH_KEY:-$HOME/.ssh/xdesk_guest_claude}
dl=${DL_DIR:-$PWD/dxvk-dl}

[ $# -ge 1 ] || { echo "usage: $0 <version> [version ...]" >&2; exit 2; }
[ -r "$key" ] || { echo "no ssh key at $key" >&2; exit 2; }

ssh_cmd() { ssh -p "$port" -i "$key" -o BatchMode=yes -o StrictHostKeyChecking=no "$target" "$@"; }
scp_cmd() { scp -q -P "$port" -i "$key" -o BatchMode=yes -o StrictHostKeyChecking=no "$@"; }

# The guest's own absolute path, so the quoting below can stay literal.
guest_home=$(ssh_cmd 'printf %s "$HOME"') || { echo "cannot reach the guest at $target:$port" >&2; exit 1; }
[ -n "$root" ] || root=$guest_home/cbt/r116

mkdir -p "$dl" || exit 1
ssh_cmd "mkdir -p '$root'" || { echo "cannot reach the guest at $target:$port" >&2; exit 1; }

sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }

rows=
for v in "$@"; do
    tar=$dl/dxvk-$v.tar.gz
    if [ ! -f "$tar" ]; then
        url="https://github.com/doitsujin/dxvk/releases/download/v$v/dxvk-$v.tar.gz"
        echo "== $v: downloading $url"
        curl -fsSL -o "$tar.part" "$url" || { echo "== $v: download failed" >&2; rm -f "$tar.part"; continue; }
        mv -f "$tar.part" "$tar"
    fi
    dir=$dl/x32-$v
    rm -rf "$dir"
    mkdir -p "$dir" || exit 1
    # The release tarballs carry x32/ and x64/; the game is 32-bit, so only x32 is staged.
    tar xzf "$tar" -C "$dir" --strip-components=2 "dxvk-$v/x32/d3d11.dll" "dxvk-$v/x32/dxgi.dll" ||
        { echo "== $v: no x32 d3d11.dll/dxgi.dll in $tar" >&2; continue; }
    ssh_cmd "mkdir -p '$root/dxvk-$v'" || exit 1
    scp_cmd "$dir/d3d11.dll" "$dir/dxgi.dll" "$target:$root/dxvk-$v/" || { echo "== $v: copy to the guest failed" >&2; continue; }
    size=$(wc -c <"$dir/d3d11.dll" | tr -d ' ')
    h11=$(sha256 "$dir/d3d11.dll")
    hdx=$(sha256 "$dir/dxgi.dll")
    far=$(ssh_cmd "sha256sum '$root/dxvk-$v/d3d11.dll' | cut -d' ' -f1")
    [ "$far" = "$h11" ] || { echo "== $v: the guest's copy does not hash to the local file" >&2; continue; }
    echo "== $v: staged $size bytes, d3d11.dll $h11, dxgi.dll $hdx"
    rows="$rows$v $size $h11 $hdx"$'\n'
done

printf '%s' "$rows" | ssh_cmd "cat > '$root/versions.txt'" || exit 1
echo "== $root/versions.txt:"
ssh_cmd "cat '$root/versions.txt'"
