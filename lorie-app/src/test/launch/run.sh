#!/bin/sh
# Run the installed launch protocol against disposable desktop helpers, without a device.
set -eu
exec python3 "$(dirname "$0")/check.py"
