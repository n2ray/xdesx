# Listening: what a machine cannot check

Five minutes, in the built-in Ubuntu's terminal or in a browser. `linux/check/audio-check.sh` covers everything that
has a number; this covers the things only ears catch. Do it once per beta and after any change to `xdesk-audiod`, the
session script or `AudioSink`.

1. **Music, ten minutes.** A real track (not a test tone) in the desktop: Level 40-ish, no clicks at the starts and
   ends of tracks, no slow pitch wobble (the give-away of a resampler fighting a clock, which this device does not
   have). Skip around in the track and let it sit.
2. **A sine, 440 Hz, one minute.** `speaker-test -t sine -f 440 -c 2` or a tone file: any warble, beating or "swim"
   means the graph is being rate-matched. Silence between test cycles must be silent, not a hiss or a click.
3. **Lip sync.** YouTube in Chrome, a talking-head clip in mpv (`mpv --no-config talk.mp4`), full screen. Speech
   should be neither early nor late — if it is, the number in `pw-dump`→ProcessLatency and the logcat line "audio
   latency" say what the device thinks; write both down.
4. **Under load.** Start a compile or a game and keep music going: clicks are what the 10-minute check counts, but only
   ears say whether a *small* one is audible.
5. **Silence and resume.** Pause a player for a while, then play again: the first note must not be cut and must not be
   late. Same for a browser tab that was quiet for a minute.
6. **Microphone.** A WebRTC call (Chrome Meet with a second device), then a 30 s recording played back: no choppiness,
   no 40 ms holes, level like a laptop's microphone, no echo of the desktop's own sound.
7. **Bluetooth headset.** Connect while playing, then disconnect: sound moves (within a second), no click at either
   end, and the headset's own microphone is used in a call.
8. **HDMI / external display.** Unplug and replug while playing: the sound falls back to the phone and comes back, and
   the sink says so (`pw-dump` → `node.description` = "XDesk (…)").
9. **Privacy cover.** Cover the front screen while music plays: it goes silent and comes back at the same place, no
   click.
10. **Session restart.** End the desktop and start it again: sound within a few seconds, one `audio connected` in
    `/tmp/xdesk-audiod.log`, and `pgrep -x 'pipewire|xdesk-audiod'` still shows one of each.

Anything that fails: note what, where (which of the ten), and whether the automated checks were green at the time.
