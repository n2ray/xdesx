# xdesx 1.0.1-beta.5

Update both Android apps on a trusted network. Control, pairing and audio still use plaintext TCP.

- Wireless desktop and fullscreen Mac passthrough prefer H.264. A running HEVC Mac
  session can switch on its authenticated connection when entering wireless fullscreen.
  New phone-only and HDMI sessions keep their existing codec selection.
- The receiver prefers a hardware decoder capable of 60 fps. Short input stalls get
  one more chance to submit the same frame. Stale decoded frames can be skipped
  when a newer picture is ready.
- If the codec blocks while UDP packets keep arriving, try a bounded local decoder
  restart and request a keyframe. After a terminal decoder stall, stay on TCP until
  the video format or connection changes. Network failures keep their retry policy.
- Phone logs now separate input retries, timeouts, decoder resets, stale outputs
  and authentication failures. Actual frame rate depends on the source and hardware.
