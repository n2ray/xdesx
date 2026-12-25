#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
python3 -m unittest -q test_cli
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
javac --release 11 -d "$work" GuestPairingCheck.java ../../../lorie-app/src/main/java/com/termux/x11/GuestPairing.java
java -cp "$work" com.termux.x11.GuestPairingCheck "$work"
javac --release 11 -d "$work" PlatformPackageCheck.java ../../../lorie-app/src/main/java/dev/xdesx/mcplab/PlatformPackage.java
java -cp "$work" dev.xdesx.mcplab.PlatformPackageCheck
