# The sound device of the built-in Ubuntu: a clocked PipeWire sink, not a FIFO

The desktop's sound used to be a FIFO: PipeWire's `module-pipe-tunnel` wrote S16LE stereo into `/tmp/xdesk-audio`, XDesk
read it and pushed it into an `AudioTrack`, and nothing in the guest knew how fast the phone's DAC took it. That device
had no clock, no latency and no format: the graph ran off a timer (`Dummy-Driver`), the app absorbed the jitter in a
55–60 ms buffer, and the rate difference between the timer and the DAC was paid for by resampling the audio by up to
0.4 % (audible as a slow pitch wobble) and by occasional click-causing corrections.

This directory replaces it with a device that is what a sound card is on a PC: **a PipeWire node whose cycles are
started by the thing that consumes its samples**. `xdesk-audiod` is a small PipeWire-native program inside the guest; it
publishes the sink **XDesk** and the source **Phone microphone**, and it is the graph's driver. It asks the graph for
one quantum only when XDesk (the app) has said it has room for one more period — and XDesk says that when its
`AudioTrack` has taken the previous one, which is the DAC's own pace.

Consequences, in the order they matter:

| Before | Now |
|---|---|
| graph clock = a timer; DAC drift paid in buffer + 0.4 % resampling | graph clock = the DAC; the guest produces exactly the frames the phone consumed, so there is no drift to correct and nothing resamples |
| 55–60 ms of buffer at the track, 68 ms reported by AudioFlinger, ~75–80 ms end to end | 3 quanta (16 ms) at the track + one period in flight: ~25–35 ms end to end, no heuristics in the path |
| sink reports `Latency: 0 usec` to clients, so video players cannot know the delay | the app measures its queue and the device latency and the node publishes it (`ProcessLatency`, `pw-dump`); the check compares that number with what the DAC provided |
| the microphone is a FIFO whose "on" signal is a `pactl subscribe` shell loop writing a flag file | the daemon knows when a program is recording from its own source node and asks the app for the microphone directly |
| sound is only on the phone speaker (or whatever `setPreferredDevice` manages) | the app's route is sent to the daemon, which says so on the node (`XDesk (headphones)`), so the guest can see where its sound goes |
| `pkill -x pipewire` at every session start, coupling desktops to each other | a session's graph is its own: the session before it ended completely, so nothing is adopted and nothing is killed by name |
| the whole Linux graph is torn down on every session restart | the daemon restarts with the session and the app reconnects to it; sound returns in well under a second |

## What is reported, and where (measured in a VM against PipeWire 1.6.2)

`xdesk-audiod` publishes the app's measurement as `SPA_PARAM_ProcessLatency` on the sink node: `pw-dump` shows
`ProcessLatency {"quantum": 0.0, "rate": 1200, "ns": 25000000}` for 25 ms, and `audio-check.sh` compares it with the
bar. That is the mechanism PipeWire documents for a node's own delay ("the latency values are adjusted by
`SPA_PROP_latencyOffsetNsec` or `SPA_PARAM_ProcessLatency`"), and it is what the graph and anything reading the node's
params see.

Two limits are worth knowing before someone hunts them as bugs:

* A **`pw_stream`-based node cannot publish `SPA_PARAM_Latency`** — the adapter `pw_stream` wraps around a node accepts
  only `Props` and `ProcessLatency`, so the *graph's* latency chain (the number `pw_stream_get_time()` adds to a
  client's delay) does not include this device's extra delay. Making it part of the chain needs an SPA node instead of
  a stream; that is the one structural piece of this work left, and it is the reason the check verifies the node param
  rather than a client's `pw_time.delay`.
* **`pactl list sinks` always prints `Latency: 0 usec`** under `pipewire-pulse` 1.6 — the field is a hardcoded zero in
  the pulse server (`do_get_playback_latency`, `fill_sink_info`), whatever the device reports. `pactl list sink-inputs`
  has the same hardcoded field ("Sink Latency: 0 usec"). The old survey read that as the sink lying; it is the pulse
  front end not asking.

The DAC-side numbers (AudioFlinger `Latency`, `FrmCnt`, underrun counts, the app's own `audio latency … us` lines) are
in logcat: `adb -s <phone> logcat -d | grep -E "audio (latency|underrun|buffer)"`.

## The device contract

* Nominal format **48000 Hz, 2 channels, S16LE interleaved**, one period of 256 frames (5.33 ms). The node advertises
  exactly this; PipeWire inserts its own converters for every client that is not this format (44.1/96 kHz, float,
  more than two channels are downmixed by `audioconvert`), so the *guest* negotiates formats as it does with a card —
  what is fixed is only the last hop, which is the app's `AudioTrack` and the phone's DAC.
* **Node names**: `xdesk` (`Audio/Sink`, "XDesk", `priority.session=2000`) and `xdesk-mic` (`Audio/Source`, "Phone
  microphone"). Same names as before, so a `default-nodes` choice the user made still means the same thing.
* **Clock**: the driver is `xdesk-audiod`. It runs a graph cycle when the app grants a period, i.e. when the DAC has
  consumed one. `pw-top` shows the node as the driver of the graph; `Dummy-Driver` only runs while nothing plays (a
  microphone-only graph has no output to be clocked by).
* **Latency**: XDesk measures `written − playhead + device delay` from the `AudioTrack` and sends it every 250 ms; the
  daemon publishes it as `SPA_PARAM_Latency` on the sink node (`min_rate/max_rate = 1/48000`, `min_ns/max_ns`), which
  is what `pw-top`'s LAT column, `pw-dump` and `pactl list sinks` show. This is a measurement, not an estimate.
* **Underrun policy**: the app owns it, because the app is the only one that can see the DAC, and it is `AudioBuffer`
  in the app: the track starts at three periods (16 ms: one in flight, two held, and at least one native mixer buffer
  from `PROPERTY_OUTPUT_FRAMES_PER_BUFFER`), an underrun grows it by half again (3, 5, 7 ...) up to a 40 ms cap, and it
  gives a period back after two quiet minutes. A period given back is a probe: an underrun within a minute of it means
  that size is too small for this stream, so the size that held for a whole quiet window becomes the floor and nothing
  probes below it again. The cap is 40 ms because what the app reports is the buffer plus the device's own delay (about
  25 ms on the speaker) and the bar is 75 ms; the rule this replaced grew one period per underrun to 60 ms and shrank
  one period per ten quiet minutes with no memory, which took eighty minutes to give a bad start's latency back (beta
  0.3.8-43: 58 ms buffer, 82 ms reported). When it grows it sends `reset`, so the graph throws away what was queued for
  the old player instead of playing it late. `linux/check/audio-check.sh` g) runs the policy's JVM checks.

## The wire protocol (`/tmp/xdesk-audio.sock`, one connection)

`xdesk-audiod` listens; XDesk (the app) connects. Every message is an 8-byte little-endian header — a `uint32 kind`, a
`uint32 param` — followed by a payload. In the daemon's direction `param` is the payload's length where there is a
payload (PCM: one period; HELLO, ROUTE: text) and the value itself where there is none (`MIC`: 0/1); in the app's
direction it is the value itself (frames, microseconds, 0/1) and only ROUTE carries text. A `param` is never a length
unless a payload comes with it — reading it as one where there is no payload is how `MIC` was once written as nine
bytes from a null pointer, failed with `EFAULT`, and left the phone's microphone unasked for while the check counted
frames.
Fixed-size headers cost 8 bytes per 1 KiB period and make every direction, including the control direction, one
stream.

Daemon → app:

| kind | param | payload | meaning |
|---|---|---|---|
| 1 `HELLO` | length | `"XA1 48000 2 s16le 256"` | once, on connect: the device's format and period |
| 2 `PCM` | bytes | one period | the sound, in order, no timestamps (the device *is* the timebase) |
| 3 `MIC` | 0/1 | — | the app should stop/start feeding the microphone |
| 4 `BYE` | 0 | — | this daemon is going away (session end) |

App → daemon:

| kind | param | meaning |
|---|---|---|
| 1 `CREDIT` | frames | the app can hold this many more frames; the daemon asks the graph for at most that much |
| 2 `LAT` | µs | measured output latency; published on the node |
| 3 `RESET` | 0 | drop everything queued: the app made a new `AudioTrack` (route change, underrun) |
| 4 `ROUTE` | length | payload `"<type> <name>"`: the Android device the sound goes to; becomes the node's description |

`CREDIT` is the clock and the backpressure in one number. At start the app grants its track capacity (3 periods = 768
frames); every time the `AudioTrack` accepts a period it grants 256 more. The daemon never produces a frame the app has
not said it can take, so nothing is ever dropped and nothing has to be resampled.

The microphone has its own socket, `/tmp/xdesk-mic.sock`, in the other direction: the daemon listens, the app connects
**only while it has been asked for** (`MIC 1`), sends mono S16LE 48 kHz at the rate an `AudioRecord` gives it, and
disconnects on `MIC 0`. A connection is a recording — the app connects after `AudioRecord.startRecording()` and not
before — and it is also the acknowledgement: a `MIC` the app has been told is not repeated, but while `MIC 1` is
wanted and no connection came the daemon asks again every tick (4×/s), and a message the socket could not take (its
send buffer is four periods, so a busy app leaves no room) is forgotten and retried rather than counted as said.
The source timer starts when PipeWire enters streaming. It first checks for a process cycle after 20 ms, then
every 250 ms. On pause the timer stops after the app has been told to stop recording or has disconnected.
The separate playback-only `pactl subscribe` watcher in `xdesk-session` checks for streams without an output at
startup, when a playback stream appears or when output devices change. It rechecks after 100 ms before asking
Pulse to move a still-unlinked stream to the default output.

## Why this is not just a smaller buffer

The old path could only be made click-free by making the buffer big: a timer-clocked graph is late by a variable amount
the app cannot see, so the app had to guess. Here the clock is exact by construction — production equals consumption,
cycle for cycle — so the only latency in the path is the buffer the app deliberately keeps, and the corrections that
used to click (dropping a backlog, stretching a read by a frame, pausing after an underrun) are gone from the code.

What is left to absorb is scheduling, not clock: if the guest is preempted for longer than the app's buffer, the app
underruns, grows the buffer once, and tells the graph to reset. That is the same policy a PC's driver has, and it is
why `audio-check.sh` counts underruns rather than buffer size.

## Session lifecycle

`xdesk-session --audio` starts `pipewire`, `wireplumber`, `pipewire-pulse` and then `xdesk-audiod`, and every one of
them is this session's own. A session ends completely: the app ends every process of its uid but itself — SIGTERM, then
SIGKILL after two seconds (`BuiltinLinux.stopNow`) — and each Burrow loader takes its whole tree with it, so the
session that starts next finds no server of the one before it. Nothing is adopted, and nothing is killed by name: two
desktops cannot fight over one graph, because the second one's start has already ended the first.

That also retires the stale-server case the runtime-directory socket used to catch (`pw-cli info 0`): a socket without
a server is a leftover of a session that ended, and the new server makes its own. What a session must not do is
inherit one — an adopted PipeWire whose `/tmp` the app had cleared was beta.32's desktop with no microphone and no
camera.

`xdesk-audiod` exits when its PipeWire goes away (its connection is closed), which is what happens when the session's
process tree ends under Burrow. The app's `AudioSink` sees EOF and reconnects every second until the new daemon is up.

## Testing without the phone

`fake-audio.py` stands in for XDesk: it connects, consumes periods at 48 kHz against the wall clock (the part a real
`AudioTrack` does), reports a latency, asks for the microphone when told to, and writes what it received to a WAV
together with timing statistics. See the top of that file for the isolated-PipeWire recipe and `linux/check/audio-check.sh`
for what is asserted on the phone.

## Pieces

| File | What |
|---|---|
| `xdesk-audiod.c` | the device: PipeWire driver sink + source, the socket protocol, microphone demand |
| `fake-audio.py` | a stand-in for the app, for a VM without a phone |
| `test-vm.sh` | an isolated graph (own runtime dir) + device + fake app + `audio-check.sh`, for a VM |
| `listen-checklist.md` | the short manual listening list a machine cannot do |
| `../check/audio-check.sh` | the acceptance script, run in the desktop's terminal |
