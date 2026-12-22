#!/bin/sh
# Uses synthetic loopback peers only.
set -eu
cd "$(dirname "$0")/../../.."
exec ./gradlew -q :lorie-app:checkWirelessTls "$@"
