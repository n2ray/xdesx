#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
javac --release 11 -d "$out" lorie-app/src/main/java/com/termux/x11/UdpSender.java lorie-app/src/main/java/com/termux/x11/VideoPump.java lorie-app/src/main/java/com/termux/x11/AudioPacer.java \
    moonlight/src/main/java/io/github/rasulnurmamedow/moonlighthost/*.java \
    input-core/src/main/java/io/github/n2ray/xdesx/video/VideoWire.java \
    receiver/src/main/java/io/github/n2ray/xdesk/receiver/RtpVideo.java receiver/check/*.java
java -cp "$out" com.termux.x11.TransportCheck
java -cp "$out" com.termux.x11.VideoPumpCheck
if [ -n "${MOONLIGHT_NATIVE:-}" ]; then
    java -Djava.library.path="$MOONLIGHT_NATIVE" -cp "$out" com.termux.x11.MoonlightCheck
fi
if [ "${CHECK_CADENCE:-0}" = 1 ]; then
    java -cp "$out" com.termux.x11.CadenceCheck
fi
