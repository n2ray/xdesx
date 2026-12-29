#!/bin/sh
# Usage: sh tools/xdesx/apply-burrow.sh /path/to/clean/burrow/checkout
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
. "$root/lorie-app/src/main/jniLibs/burrow.lock"
patch="$root/tools/xdesx/burrow-beta9.patch"
hints="$root/tools/xdesx/burrow-hints.patch"
test "$(git -C "$1" rev-parse HEAD)" = "$commit"
git -C "$1" diff --quiet HEAD --
printf '%s  %s\n' "$patch_sha256" "$patch" | sha256sum -c -
printf '%s  %s\n' "$hints_sha256" "$hints" | sha256sum -c -
git -C "$1" apply --check "$patch"
git -C "$1" apply "$patch"
git -C "$1" apply --check "$hints"
git -C "$1" apply "$hints"
