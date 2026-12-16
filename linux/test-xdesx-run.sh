#!/bin/sh
# Exercise the packaged launcher with a temporary profile directory and a GPU helper stand-in.
set -eu
launcher=$(dirname "$0")/../lorie-app/src/main/assets/linux/xdesx-run
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export XDG_CONFIG_HOME="$work/config" PATH="$work:$PATH" VK_DRIVER_FILES=/test/session.json
cat >"$work/xdesx-gpu-run" <<'HELPER'
#!/bin/sh
echo "GPU $1"
shift
exec "$@"
HELPER
chmod +x "$work/xdesx-gpu-run"
run() { python3 "$launcher" "$@"; }
app=desktop:test.desktop
launch() { run --app "$app" "$@" -- sh -c 'echo "$VK_DRIVER_FILES|$#|$1"' sh 'arg with spaces'; }
expected='/test/session.json|1|arg with spaces'
test "$(launch)" = "$expected"
run profile set "$app" auto
test "$(launch)" = "$expected"
run profile set "$app" qualcomm
test "$(launch)" = "GPU vendor
$expected"
test "$(launch --gpu turnip)" = "GPU turnip
$expected"
# A broken profile must still stop the launch, even with an explicit GPU override.
echo 'invalid' >"$XDG_CONFIG_HOME/xdesx/profiles/desktop.test.desktop.toml"
if launch --gpu auto 2>"$work/error"; then exit 1; fi
grep -q 'xdesx-run:' "$work/error"
echo 'xdesx-run checks passed'
