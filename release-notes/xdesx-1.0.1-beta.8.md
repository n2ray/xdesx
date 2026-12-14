# xdesx 1.0.1-beta.8

Install both Beta 8 apps. Control and audio still use plaintext TCP, so use a trusted network.

- The receiver keeps intact compressed frames through short decoder stalls. It requests a fresh keyframe for sustained pressure and can clear the queue on that boundary if needed.
- Mac fullscreen can request a recovery picture during a pause in upstream video. Repeated recovery requests are rate limited.
- Audio starts with a 32 ms track request where supported. The receiver allows more room for network bursts and adapts to playback underruns.
- Phone logs include the decoder name, waits for recovery after a rejected UDP picture, audio underruns, discarded audio blocks, track write errors and effective buffer size.
- The 60 fps target depends on source content, network and display hardware. Test with sustained motion on the intended receiver.
