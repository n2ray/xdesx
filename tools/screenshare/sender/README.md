# Mac media experiment

This is an isolated H.264 video sender and lab receiver. It does not negotiate
Apple Screen Sharing, forward input or carry audio. It has no production listener.
Use a recent macOS SDK, Apple hardware AVC and ffprobe.

    swiftc -O -parse-as-library Sender.swift -o sender
    python3 test.py ./sender

Each access unit contains a four-byte big-endian size, eight-byte signed big-endian
source microsecond timestamp and Annex B bytes. Hardware encoding is mandatory.
The chart uses scheduled times, skips missed ticks and changes per frame. The first
six seconds of the 12-second comparison target 60 Hz and the rest target 120 Hz.
The host bridge adds a four-byte zero terminator. On a paired lab device, with
ANDROID_SERIAL set and ChartActivity built into the lab APK only, run
`python3 bridge.py ./sender` and open the chart once. The bridge only serves
the synthetic comparison via a temporary adb reverse mapping. Use on a trusted
test device only. Loopback does not authenticate applications.

For a separate local window experiment, invoke `./sender WINDOW_ID 60 10` with
a numeric ID of a window you are authorized to capture and stdout redirected
to a trusted local consumer. Existing screen capture access is required.
No default window or display is selected. Window samples use ScreenCaptureKit
timestamps and only complete frames. The requested cadence is an upper bound.
Never send private windows through the chart bridge. A deployable desktop
transport would still need authenticated pairing, encrypted media, audio,
congestion control, input and reconnect handling.
