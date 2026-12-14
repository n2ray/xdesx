# xdesx 1.0.1-beta.6

Install both Xdesx apps. Use a trusted network because control and audio still use plaintext TCP.

- Embedded Moonlight Host and Moonlight Common C video transport with Reed-Solomon recovery, plus low-delay stereo Opus audio in 5 ms frames.
- Wireless Mac fullscreen forwards compressed video to the same receiver. H.264 remains preferred. New configuration waits for a keyframe before the previous decoder is flushed. The return to desktop uses the same handoff.
- Android receiver uses Moonlight low-latency decoder options and prioritizes the latest decoded picture. A switch on the receiver enables compatibility mode for the next connection.
- Xdesx retains its own pairing, video encryption, independent cursor and controls. A stock Moonlight app cannot pair with this embedded profile.
- Phone-only and HDMI playback retain the existing screen sharing path.
