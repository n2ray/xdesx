# xdesx 1.0.1-beta.14

Install both test APKs for the new Linux sound path.

- Mix Linux PCM directly with Android audio before encoding 5 ms Opus blocks. Keep local playback, privacy mute and older receivers compatible.
- Use the phone display clock for Linux audio and report estimated playout error. The ±20 ms goal still needs playback measurements.
- Recover Mac and desktop audio UDP automatically after a confirmed probe while TCP continues to carry sound.
- Absorb short audio bursts, limit resampling and preserve frames still ahead of the sound clock.
- Keep the independent cursor immediate and limit video waiting during Linux interaction.
