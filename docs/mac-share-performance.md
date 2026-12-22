# Mac screen sharing — what a received picture costs the phone

A survey, not a change: where the time and the allocations of the Mac's picture go on the phone, and which
optimisations are worth their risk. The numbers marked *measured* come from the private prototype's 2026-11-22
LAN run on the same phone and Mac (`phone-probe/README.md` there), or from a JVM benchmark of the code in this tree
(reproduced below). The original survey predates the on-device audio-resume investigation at the end of this document.

## The path

    UDP 5901 → MacMediaPort's receive thread (one DatagramSocket, 4 MiB receive buffer)
             → copy into a 4096-slot queue (AvcReceiver.Reader)
    consumer thread → SrtpStream.open (HMAC-SHA1-80, then AES-256-CTR)
             → index check + 12 ms reorder window (parts, pending)
             → one access unit per picture: NAL reassembly, Annex B, parameter sets
    → ScreenShareSession.frame (wait for the audio-anchored due time, then MediaCodec.queueInputBuffer)
    → hardware decoder → Surface (SurfaceView) → the display's compositor

Decode, presentation and the panel are outside the app; everything above is Java on a receive thread, a consumer
thread and the render thread that calls `releaseOutputBuffer`.

## What it costs

**SRTP is not the problem.** Per packet, `SrtpStream.open` — HMAC-SHA1 over the packet plus its rollover counter,
AES-256-CTR over the payload, index estimation and a constant-time tag compare — costs, on this Mac's JVM 21 through
JCA (AES and SHA through the CPU's crypto extensions):

| payload | per packet | throughput |
|---|---|---|
| 200 B | 0.48–0.52 µs | ~400 MB/s |
| 700 B | 0.52–0.57 µs | ~1.3 GB/s |
| 1372 B | 0.89–1.22 µs | ~1.1–1.4 GB/s |

The prototype's still desktop sent 5078 packets in 30 s (169/s); a busy 4K desktop at 20 Mbit/s is ~1800/s. At 1 µs
per packet that is 0.2 % of one core, and a phone core three times slower is still under 1 %. (A throwaway loop over
`SrtpStream.open` with pre-built packets, 60000 per round, 4 rounds, JDK 21 on the M-series Mac; the numbers are what
matter, not the harness.)

**The phone-side share of the latency is small too.** First packet of a picture → the decoder's render callback was
*measured* at 22.7 ms median, 38.6 ms P95. Of that, the Java receive path is well under a millisecond:

| step | cost |
|---|---|
| UDP read, copy into the queue | ~20 µs |
| SRTP (above) | 1–5 µs for a 4-packet picture |
| reassembly and Annex B (~4 KB) | ~20 µs |
| the wait for the audio anchor (`videoWaitMs`) | 0–2 ms, from the audio report |
| decoder + compositor + panel | the remaining ~20 ms |

The end-to-end number is different in size and in owner: Mac draw → PixelCopy was 78 ms median / 147 ms P95, so the
Mac's capture, encode and packetisation are about 50 ms of it, the network ~5 ms (clock sync 5.46 ms), the phone
~22.7 ms. 45–47 presented frames per second on a 60 Hz panel, 1999 decoder callbacks in 35 s (57.1 fps requested).

**Allocations per picture** (~4 RTP packets at 1080p on a still desktop, up to ~30 on a busy 4K one), all short-lived:

| where | per packet | per picture |
|---|---|---|
| UDP reader | 1 `byte[]` + 1 `Incoming` | 4 |
| `SrtpStream.open` | 1 `IvParameterSpec` + the payload `byte[]` (+ the 20-byte HMAC result) | 8–12 |
| `parts` / `pending` | 1 boxed `Long` + 1 tree node | 4–8 |
| `flush` | — | an `ArrayList`, a `ByteArrayOutputStream` (and its array), its `toByteArray` copy |

About 30 objects and 2.5 KB per picture beyond the payload itself: ~1300 objects/s at 45 fps, which ART's young
generation absorbs (the prototype logged 0 queue overflows over 5078 packets).

## Optimisations, by expected gain per risk

1. **Tell the decoder this is realtime video.** `KEY_LOW_LATENCY` is set and the low-latency feature enabled, but not
   `KEY_OPERATING_RATE` (= the stream's fps) or `KEY_PRIORITY` = 0. Qualcomm's c2 decoders batch and add a frame of
   delay when they believe the stream is not realtime. Expected 3–8 ms off the 22.7 ms, at three lines in
   `openDecoder`. Not done: it has to be shown on the phone (`XdesxFrame` tracing prints `maxWait` per picture), and
   a wrong operating rate can make a decoder drop pictures.
2. **Decrypt into the codec's input buffer.** Today the payload is copied socket → queue → decrypted array → codec
   input buffer. Decrypting straight into the `MediaCodec` buffer when the access unit is queued removes one memcpy
   and one allocation per packet (~0.3 % CPU, <1 ms latency). It needs the payload to carry offset and length instead
   of being a `byte[]`, touching the whole receive path: worth it only when something else needs the same refactor.
3. **A ring instead of `TreeMap<Long, …>`** for `parts` and `pending`: the indices are contiguous within the 12 ms
   window, so two arrays remove two boxing allocations and the tree operations per packet (~1–2 µs/packet). Cleanup
   value, not latency.
4. **Keep the `Surface` path.** A `TextureView` would add a GPU copy (2–3 ms at 4K) and buys nothing here; it is only
   needed if the picture must be transformed or animated by the app.
5. **Not worth doing:** hand-rolling the AES counter keystream to avoid `Cipher.init` per packet (1 µs → ~0.7 µs
   measured headroom), a native SRTP implementation, or caching `IvParameterSpec` (JCA copies the IV anyway).

Two things the survey rules out as causes of the 78 ms: the audio anchor (`presentAt` may hold a picture up to 500 ms
behind the sound, but the audio report's `videoWaitMs` was 0–2 ms in the measured session) and the receive queue
(0 drops, 4 MiB socket buffer).


## Local audio resumption in 1.2.0

On the 15 Ultra running beta.20, 15 of 18 local audio starts in a four-minute sample were followed
by a 251–404 ms gap between video output buffers. The corresponding first-packet intervals were
0.4–153.3 ms. Several later samples showed the delay building up before decoder input. A ten-second
snapshot of the most recent wait can miss this entirely. Long intervals where the first packets
were also far apart need to be investigated separately.

After silence the first usable speaker timestamp changed the reader's deadline from immediate
to the full audio lead in one picture. The same reader drains the RTP queue and submits decoder
input. An immediate change in phase therefore held up every picture behind that one.

The local clock now starts at the current picture and corrects its phase by at most one fifth of
the sender's frame interval, capped at 10 ms per picture. When the anchor expires, queued video
can catch up at twice its normal cadence. The trade-off is transient skew during acquisition.
For example, a 350 ms lead at 60 fps takes about 1.75 s to converge under steady input. The
audio prebuffer, drag override, direct relay timestamps, packet queue and codec settings are unchanged.

Run `sh lorie-app/src/test/screenshare/run.sh` with the Android SDK available. `AudioResumeCheck`
replays continuous audio and repeated short sounds at 30, 60 and 120 fps, including timestamp wrap,
clock expiry and source changes. At 60 fps and 350 ms lead, a deterministic replay of the old
scheduler gave a 366.7 ms peak submission interval. The new scheduler gave 20 ms. These are
computed deadlines, not display measurements.

For live verification, keep the same Mac, output size and network. Play continuous motion first
silently, then with short sounds separated by several seconds of silence, then with sustained
speech. Compare submission gaps against first-packet intervals and check sustained lip sync.
Repeat while dragging, after hiding and restoring the picture, and across a relay handoff.
Check for decoder drops, audio underruns and queue overflow. A quiet desktop can legitimately
send no frames for long periods.

## Separating missing audio from playout starvation

A local Mac AAC-ELD unit carries 480 stereo frames (10 ms at 48 kHz). On beta.21 the
15 Ultra started with 7,680 frames ready, yet the first playback accumulated 2,208
underrun frames. During a later restart, five additional underruns occurred while
`lost` stayed at 76 and `late` stayed at zero. A sequence gap alone cannot explain
this. A ten-second report cannot identify which stage stalled within it.

* Decode continuously. For a fresh local stream, start priming at the first nonzero
  PCM sample in either channel. Keep the whole block and its tail. The 160 ms prime,
  200 ms requested buffer (or platform minimum), one-second quiet timeout and
  forwarded AAC path are unchanged.
* When a later sequence exposes a hole, allow up to 60 ms for local reordering.
  During playback reserve 30 ms of the remaining track for polling, decode and
  mixing. Check up to 12 packets already queued at expiry. Forwarding retains
  its 20 ms window. A stall with no later packet cannot trigger this mechanism.
* Read successive `XdesxShareAudio` reports from the same worker. `arrivalGaps` counts
  forward sequence holes before queueing and authentication. `reordered` includes
  duplicates. The two are diagnostic hints only. Compare `queueDrops` (full input
  queue), `rejected` (authentication failures for the current key), `late`, `lost`
  (unresolved units), and `concealed` (units replaced with silence). No counter
  measures audible cuts. `shortWaits` counts reduced reorder budgets.
* `arrivalStalls` counts gaps of at least 60 ms at the socket reader. `lastStallMs`
  retains the last such interval. `maxFeedGapMs` is the maximum interval between
  PCM feeds during the report period, excluding intentional pauses. Compare these
  with deltas in Android's `underruns`. A reader stall can also be local scheduling.
  Correlate with sender timing before attributing it to the network.

Run the screen-sharing checks above, including `AudioPlayoutCheck`. For a live
comparison start silently, play a short notification, then sustained audio, and
repeat after a pause. Verify that silent startup keeps `pcmFrames` at zero, that
the first note plays, and that underruns, late arrivals and picture delay do not
increase. Repeat over the same network and with a direct relay.

### Distinguishing late delivery from local codec polling

The audio reader reports `peakArrivalStallMs` for the same nominal ten-second
window as `maxFeedGapMs`. The peak resets on read and is zero if there was no
reader interval of at least 60 ms. The two peaks can describe different packets.
Check actual playback first. The reader runs during intentional silence too.
Compare a separate, regularly paced UDP stream over the same path and scheduler
waits before blaming the decoder. A 354 ms reader gap also observed by an
independent socket exceeds a full 200 ms track even with instantaneous decode.

For up to 20 submitted units after a reader stall during local playback,
the worker can spend up to 2 ms of its ordinary 10 ms
poll on the first codec output after submitting a batch when both queues
are empty. On timeout it subtracts this allowance from the next network poll.
During bursts, after writing PCM, return to an already queued packet when
at most one input unit remains in the decoder. Only this worker removes
packets. With a deeper backlog or an empty FIFO, keep draining output.
Forwarding, priming, the track capacity and reorder policy stay unchanged.
Do not pad a delayed stream or discard late-but-intact sound to hide stalls.

Test ordered ten-millisecond input as well as a delayed burst. Compare all
output timestamps and frame sizes, actual startup time, per-thread CPU time,
decoder calls and underrun deltas. Replay without an audio device can check
codec behavior but cannot measure speaker latency or audible interruptions.

### Open follow-up — long delivery gaps (1.2.0-beta.23)

Deferred after the 15 Ultra tests on 2026-12-22. Local polling changes reduce
avoidable waits but do not prevent starvation on long delivery gaps. Replaying
three measured arrival traces with synthetic AAC on the phone and a simulated
200 ms sink produced six underrun events on both builds. A separate steady
trace had none. This is not a measurement of speaker latency.

An independent UDP probe and the audio reader both stalled for 354 ms.
Requesting low-latency Wi-Fi on the phone did not reliably remove the gaps.
Higher Mac-to-gateway round trips coincided with later packet arrivals on
the phone. The cause of the longest stalls is still unconfirmed.

Next time, compare Mac Wi-Fi with wired Ethernet, keeping the phone, network
path beyond the gateway, video and pause sequence as similar as possible.
Correlate sender pacing, both gateway delays, reader and feed peaks, actual
mixer deficits and A/V timing during audible playback. Keep present latency
targets and do not conceal late delivery by discarding intact samples.
