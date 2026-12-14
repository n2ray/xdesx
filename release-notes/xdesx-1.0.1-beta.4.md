# xdesx 1.0.1-beta.4

Install both Android apps on a trusted network. Control, pairing and audio still use plaintext TCP.

- Fullscreen Mac sharing starts over TCP. After the receiver confirms its first picture,
  the phone probes UDP and switches on a fresh independent frame. An idle desktop can
  keep the verified path alive. Loss recovery requests a keyframe from the active source.
- Switching between compatible video sources reuses the decoder after flushing old references.
  A failed direct handoff stays on desktop video until fullscreen is opened again.
- The X desktop sends its cursor separately to compatible receivers. Slow HEVC desktop
  output can trigger a single AVC fallback. The receiver prefers a low-latency decoder
  and skips stale decoded pictures only when a newer one is already available.
- Audio uses shorter blocks and a smaller playback budget. Actual buffering depends on the device.
- Ending a cast follows the same viewer and fullscreen recovery path as unplugging a display.

Check XdesxWireless logs for desktop cursor separation, Mac direct confirmation, UDP readiness
and receiver statistics. Test a still desktop, motion, fullscreen transitions, a lost network,
and returning to the phone. Output FPS and decode timing do not measure screen-to-screen delay.
