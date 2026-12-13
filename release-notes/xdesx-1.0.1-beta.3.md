# xdesx 1.0.1-beta.3

Update both Android apps on a trusted LAN. Legacy peers keep their original video path.

- Fullscreen native macOS Screen Sharing can forward H.264 or HEVC directly to a compatible
  Android receiver over TCP. The phone handles cursor, input and audio. It suspends desktop
  encoding and releases local Mac decoding after the receiver acknowledges a picture.
  Windowed use, the fullscreen toolbar and unsupported modes use local composition.
- Ordinary wireless desktop video can use hardware HEVC with AVC fallback. UDP retains XOR
  repair and path probing, with a separate socket reader and an 8–20 ms reorder budget.
- Audio playback can delay a frame by at most 32 ms. Receiver input prioritizes interaction.
  Phone logs include decoder output time, render callbacks, socket queue drops and audio backlog.
- Extended video frames use AES-GCM. Pairing, control and audio remain unencrypted. Do not
  use an untrusted network. The new path is not a secure tunnel.

For testing, log XdesxWireless and XdesxScreenShare. Verify "Mac direct confirmed, local
decoder released", then return to a window and verify desktop video and cursor recovery.
Exercise toolbar, resize, reconnect, idle Mac, unsupported HEVC, audio and rapid fullscreen
switches. Hardware latency, visual quality, power and frame rate still need device tests.
