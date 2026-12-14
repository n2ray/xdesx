# xdesx 1.0.1-beta.9

Update both apps for the new playback diagnostics. Use a trusted network because audio and control still use plaintext TCP.

- The MS AVC receiver requests extra decoder capacity on supported Android versions, prioritizes output and avoids additional sync delay on late frames. Configuration failures retry the normal profile.
- Mac fullscreen coalesces refresh requests during sparse video and avoids duplicate full updates after handoff. Packet loss still triggers recovery.
- Audio capture uses 5 ms reads. Short bursts can temporarily use a bounded reserve. Receivers without underrun telemetry use the playback head to detect a dry track.
- Compatible wireless receivers can draw a separate pointer for fullscreen Android apps. Native game passthrough keeps its own input route.
- Logs separate Mac picture arrival, phone forwarding, decoder input and render callbacks. Check the actual projector with sustained motion before evaluating the 60 FPS target.
