# xdesx 1.0.2-beta.1

This beta updates the built-in Ubuntu session. Install xdesx.apk over 1.0.1. Save your work first because the update restarts the session. The receiver protocol is unchanged.

- Reduce decoder wakeups when hardware video playback pauses. A new frame can wake the decoder immediately.
- Stop playback and microphone timers when idle. Check microphone demand sooner when recording starts.
- Restore the audio route watcher. Only streams that still have no output after a second check are sent to the default device.
- Skip a second Python startup when Linux apps inherit the desktop GPU.
- Skip per-frame X11 profiling clocks unless diagnostics are enabled. GPU synchronization stays enabled.

Please test video pause, resume, seeking and exit, repeated playback and recording, and apps using a saved GPU profile. Battery life and thermal impact still need measurement.
