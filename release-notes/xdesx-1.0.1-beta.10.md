# xdesx 1.0.1-beta.10

Install both APKs for the full update. Audio and control still use plaintext TCP. Use a trusted network.

- Mac passthrough and desktop casting use a dedicated UDP video writer. Encryption, packetization, repair data and datagram writes run separately from pointer and audio messages.
- A bounded, paced video queue limits catch-up bursts. Overload discards an unsent reference chain and requests an independent frame before resuming.
- The receiver combines queued pointer moves and avoids extra sync delay on late Moonlight output across devices.
- The phone spaces bursty Opus reads and both devices prioritize audio work. Mac refresh requests are combined while preserving upstream loss recovery.
- New sender counters report queue depth, waiting time and unsent pictures. Check rendering and audio on the target network before evaluating the 60 FPS goal.
