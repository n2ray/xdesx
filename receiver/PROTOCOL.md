# xdesx wireless display protocol, version 2

The xdesx phone app sends the external desktop to **XDesk Receiver** on an Android device. See the [pairing instructions](README.md) for user-facing steps. The receiver name, service identifiers and wire formats are shared with XDesk. Sections about browser and computer clients describe interoperability and do not imply those controls appear in xdesx.

## Discovery

- The receiver listens on **TCP port 47140** and registers an mDNS service through `NsdManager`:
  type `_xdesk-display._tcp`, instance name = the receiver's name (the device name), TXT records `id` (the
  receiver's id, see below) and `v` (`1`).
- The phone browses for that type. Where mDNS does not cross the network (another subnet behind NAT), the user types
  the receiver's address; the receiver shows it on its idle screen.
- The **phone connects to the receiver**, never the other way: the receiver may sit in a subnet the phone can reach
  but not the reverse.

## Encoding

Big-endian throughout. A **string** is a u16 byte length followed by that many bytes of UTF-8. Lengths above 1024
bytes are an error.

## Handshake

1. Phone → receiver, `HELLO`:
   - 4 bytes magic `XDSK`
   - u8 version, `2`
   - string phone id (random, made once per XDesk install, 32 hex characters)
   - string phone name (shown on the receiver while pairing and streaming)
   - string phone nonce: 32 random bytes as 64 hex characters, new for each connection
2. Receiver → phone, `CHALLENGE`:
   - u8 status `5`
   - string receiver id
   - string receiver name
   - string receiver nonce (like the phone's)
   - string receiver proof: `proof("receiver")` with the token paired with this phone id, empty if there is none

   The phone looks up the token for that receiver id. Only if it has one and the receiver proof is right does it send
   `ANSWER`, a string `proof("phone")`; otherwise it sends an empty string. The token itself is never sent.

   `proof(label)` is HMAC-SHA256, keyed with the token's UTF-8 bytes, over the UTF-8 of `label \n phone id \n receiver id
   \n phone nonce \n receiver nonce`, as 64 lowercase hex characters.
3. Receiver → phone, `WELCOME`:
   - u8 status: `0` OK, `1` PAIR (a code is now on the receiver's screen), `2` BUSY (another phone is streaming),
     `3` VERSION (unsupported version, sent right after the version byte, instead of `CHALLENGE`), `4` REFUSED (too
     many failed pairings)
   - string receiver id (random, made once per receiver install, 32 hex characters)
   - string receiver name
   - only with status OK:
     - string token: a new token when this connection just paired, otherwise empty (keep the old one)
     - u16 width, u16 height: the size the receiver wants, in pixels, landscape or portrait as its screen is now,
       already capped to what its decoder handles (see below), both even
     - u16 density: the receiver screen's density in dpi, as `DisplayMetrics.densityDpi`; a computer says 160 for each pixel per point of its window (a Retina window 320), and 160 alone tells the phone nothing
     - u16 refresh rate in frames per second, rounded
     - u8 codecs: bit 0 H.264 (always set), bit 1 H.265, bit 2 with bit 1: takes a Mac passed through (see below), bit 3: optional [UDP video](#optional-udp-video), bit 4 with bit 3: verified UDP probes and feedback, bit 5: extended video format (below), bit 6 with bit 7: not a computer (see below), bit 7 this receiver sends keyboard and mouse input as the web display does (XDesk for a computer)
4. While the status is PAIR, the phone sends `CODE`: a string with the 4 digits the user typed. The receiver answers
   with another `WELCOME`: OK (paired, with a new token), PAIR (wrong code, try again, same code still shown) or
   REFUSED. After 3 wrong codes the receiver answers REFUSED, closes, and shows a new code next time.
   Failed pairings count across connections, a pairing that ends without any code included: 3 lock the address out for
   a minute, 10 from anyone within 10 minutes pause pairing for 10 minutes, and 30 in all until one succeeds close
   pairing until the receiver app is opened again. A phone with a valid answer is not affected.
   Either side may close at any time; the user cancelling on the phone closes the socket.

Pairing: the receiver stores phone id → token (32 random bytes as 64 hex characters) and accepts a right answer
without asking. The phone stores receiver id → token. A wrong or empty answer gets PAIR. The receiver offers "Forget
paired phones". The new token in the OK after a pairing, the codes, audio, control traffic and legacy video travel unencrypted.
Use a trusted LAN even with extended video because observing the first pairing exposes its token. A device that only announces a receiver's id learns nothing
about the token.

Limits: at most 16 connections that have not proved themselves, 4 per address; more are closed at once. The HELLO and
answer must arrive within 10 seconds, and a pairing ends 2 minutes after it began, however slowly bytes come. A
connection holding the receiver is only replaced by a phone with a right answer: its own earlier connection, or one
still pairing. Everything else gets BUSY.

Any status other than OK, PAIR and CHALLENGE ends the connection after it.

## Messages

After an OK, both sides send framed messages: u8 type, u32 payload length, payload. Payloads above 16 MiB are an error.

Phone → receiver:

| Type | Name | Payload |
|---|---|---|
| 1 | VIDEO_FORMAT | u32 codec (`0x68323634` "h264" or `0x68323635` "h265"), u16 width, u16 height. Sent first and again whenever the size changes; the receiver resets its decoder |
| 2 | VIDEO_FRAME | u64 presentation time in µs, u8 flags (bit 0 codec config, bit 1 key frame), then the encoded data |
| 3 | AUDIO_FORMAT | u32 sample rate, u8 channels, u8 encoding (`1` = 16-bit little-endian PCM). Version 1 always sends 48000, 2, 1 |
| 4 | AUDIO_DATA | u64 presentation time in µs, then PCM |
| 5 | PING | empty |
| 6 | BYE | empty: the phone stops on purpose; the receiver goes back to its idle screen at once |
| 18 | FEATURES | u32 bitmask of what this phone understands, sent right after the session starts, and again whenever the stream starts over on a new connection (a receiver came back, a browser returned). bit 0: the ANDROID (27) actions 4 and 5; bit 1: a Mac keyboard, told in KEYBOARD (32), whose Command arrives as KEY_LEFTMETA/RIGHTMETA (125/126), untranslated; bit 2: SETTINGS (19); bit 3: this phone says whether the picture contains a cursor (INPUT_MODE 3), and expects the receiver to hide its own pointer when it does. bit 4: SCROLL_FINE (33); bit 5: TOUCH (34); bit 6: TOUCH_MODE (35), one 像电脑 / 像平板 per app for the phone and XDesk Receiver. A receiver that never gets it assumes 0 Bit 7 (128) grants desktop touch on the current receiver connection only. With this bit set, send TOUCH (34) for finger input in either mode and TOUCH_MODE (35) to choose direct touch (1, initial) or touchpad (0). The phone handles gestures. This bit grants no keyboard, clipboard or file access. |
| 19 | SETTINGS | UTF-8 JSON object, every field optional. Only to a receiver that said FEATURES bit 2 |
| 16 | CURSOR_SHAPE | Only to a receiver with codecs bit 2. u16 width, u16 height, u16 hot spot x, u16 hot spot y, each 0 to 65535 of the picture's **width**, then the cursor as PNG (at most 1 MiB): draw it over the picture |
| 17 | CURSOR_POSITION | Only to a receiver with codecs bit 2. u16 x, u16 y (0 to 65535 across and down the picture), u8 shown: where that cursor's hot spot is; 0 hides it |
| 19 | SETTINGS | UTF-8 JSON object, every field optional: `naturalScroll` bool (default false), `pointerSpeed` and `scrollSpeed` numbers, 1 the default, in the units the phone's own settings use (INPUT.md §12). Sent right after the session starts and again whenever one of them changes; a receiver that never gets it keeps its defaults. A computer receiver (the Mac app) takes no field: its own scrolling goes as the computer made it |

Receiver → phone:

| Type | Name | Payload |
|---|---|---|
| 5 | PING | empty |
| 6 | BYE | empty: the user closed the receiver |
| 7 | SIZE | u16 width, u16 height, u16 density: the receiver's screen changed (rotation, resolution) or its density (a window moved to a screen with another scale). The phone may follow with a new VIDEO_FORMAT |
| 8 | KEY_FRAME | empty: the receiver lost sync (decoder reset, dropped data) and needs a key frame |

Each side sends a PING after 2 seconds without sending anything, and treats 6 seconds without receiving anything as a
lost connection.

## Behaviour

- **Codec config:** the phone sends the encoder's codec config (SPS/PPS, VIDEO_FRAME with flag bit 0) after every VIDEO_FORMAT, usually only then. A receiver that resets its decoder feeds the last config again before the next key frame; KEY_FRAME may be answered with a key frame alone.
- **Density:** the receiver reports its screen's own `densityDpi`, not scaled to the size it asks for. The phone chooses the display's density itself (XDesk: as for a monitor of that width, 1920 wide is 160 dpi).
- **Video:** H.264 without B-frames; the receiver decodes with low latency and shows each frame as soon as it is
  decoded, subject to the bounded audio synchronization below. It keeps the picture's aspect ratio, black around it. If the decoder cannot keep up,
  the receiver may drop frames until the next key frame and send KEY_FRAME.
- **Size the receiver asks for:** its screen's real size, scaled down to fit the decoder's largest supported size
  (`MediaCodecInfo.VideoCapabilities`) and at most 1920 on the long side, keeping the aspect ratio, rounded to even.
- **Audio:** 10 ms PCM or 5 ms Opus blocks. The receiver requests 32 ms on supported audio tracks.
  Samples with new underruns raise the request in 8 ms steps to 56 ms. Each quiet 8 s
  lowers it by one step. Budget 60 ms total or the effective track size plus 20 ms if
  larger, including writes in flight. Device minimums may exceed the requested size.
  A burst that would overflow the budget can temporarily expand it in 8 ms
  steps up to 24 ms extra, decaying one step after each quiet 8 s. If underrun
  telemetry is unavailable, an empty track after a gap of at least 15 ms or after
  reaching 20 ms of queued sound can also grow this reserve. Only the writer
  waits up to 10 ms to prime the dry track. Hardware underruns remain unknown.
  Small queue errors change PCM duration by up to 2% before the hard overflow limit.
  Ordinary video waits at most 8 ms for audio. Interaction skips this wait, then
  restores it gradually after 200 ms. For Mac video on a shared clock, the receiver
  schedules presentation independently of cursor motion as described below.
- **One phone at a time.** A second phone gets BUSY.
- **Idle screen:** the receiver's name, its address and port, and how to start from XDesk. While pairing, the
  phone's name and the 4-digit code in large digits. While streaming, only the picture.

## Mac passthrough

When a Mac window or desktop (from Sill) is what the streamed display shows, and the receiver set codecs bits 1 and 2, the phone forwards the Mac's HEVC as it came, without decoding it: a VIDEO_FORMAT with `h265` and the Mac picture's size (never larger than the size the receiver asked for), the parameter sets as a codec config frame, then the Mac's frames. The Mac's cursor is not in that picture: CURSOR_SHAPE and CURSOR_POSITION say what to draw and where. KEY_FRAME is passed on to the Mac. When the Mac leaves the display the phone hides the cursor (CURSOR_POSITION with shown 0) and sends a VIDEO_FORMAT with `h264`, its codec config, and a key frame. A receiver without bit 2 always gets H.264: the phone decodes the Mac and encodes the display, as for anything else.

## Web display (browser as the receiver)

XDesk can also serve the display to a browser (More → Show in a browser). Here the **phone is the server**:
it listens on **TCP port 47150** for HTTP/1.1, serves the page (`/`, `/xdesx.js`, `/xdesx.css`, `/manifest.webmanifest`,
`/icon.png`, `/icon-512.png`, `/icon-maskable.png`, `/awake.mp4`) and accepts a WebSocket at `/ws`. There is no pairing: the user turns it on while it is needed, and it is off again when XDesk ends.
It answers only on the addresses the switch lists (Wi-Fi, hotspot, USB tethering, Ethernet, Tailscale; IPv4); connections on other interfaces (other VPNs, mobile data, IPv6) are closed at once. A request whose `Host` is not the address it arrived at gets 404, a WebSocket with another `Host` or `Origin` 403, so other web pages cannot use it. Before the stream at most 16 connections, 4 per address; each must finish its requests within a minute and send its hello within 15 seconds; messages are at most 8 KiB.

If a browser's connection is lost without a BYE, the phone keeps the session and its display for 8 seconds. The same browser id then continues it, and the display takes the page's size if that is another one: after `ok` it gets VIDEO_FORMAT, the codec config and a key frame, as at the start.

First, as JSON text messages:

1. Browser → phone: `{"hello":1, "id":"<32 hex, made once per browser>", "name":"iPad Safari", "w":<px>, "h":<px>, "dpr":2, "hevc":true, "rtc":true, "retry":false, "hidden":false}`. `w` and `h` are the page's area in device pixels, and the desktop takes its shape; SIZE (7) follows when it changes, with 160 times `dpr` as the density. `retry`: the page reconnects by itself; without it, the user opened the page, and an older page of the same browser id loses its connection to this one. `hidden`: the page was not on the screen, for the log. `hevc`: the page can decode `h265` with WebCodecs, and over WebRTC if it has that; `rtc`: it takes [the video over WebRTC](#web-display-video-over-webrtc). VIDEO_FORMAT says which codec it gets. A page that fails at it connects again without.
2. Phone → browser, `{"status": ...}`:
   - `ok`, with `phone` (its name), `version` (XDesk's; a page that was loaded from another version reloads), `w`, `h` (the size it streams: the page's, at most 2560 on the longer side and at least 720 on the shorter one, aspect kept, even) and `view` (true: the phone ignores the input messages below, and the page sends none; false only for a browser id whose user was allowed to work the desktop, on the phone under Wireless display). The binary protocol starts.
   - `control`, during the stream, with `view`: the phone's user allowed this browser to work the desktop, or took that back.
   - `ended`, with `reason`: the phone could not start, or it stopped in a way trying again would not help (no injector, no display). The browser shows the reason and does not reconnect by itself. Also sent after a stream, before the phone closes.
   - `busy` (the phone streams elsewhere now), `closed` (XDesk is not open on the phone), `version`: the phone closes the WebSocket.

After `ok` each binary WebSocket message holds exactly one message of the framing above (u8 type, u32 length, payload),
both ways, with the same types, timing and pings. The browser decodes with WebCodecs, or with Media Source
Extensions by wrapping each frame in a fragmented MP4 segment. Browser → phone also has input, which only the web
display sends.

The page of xdesx's desktop sends POSITION, BUTTON, SCROLL_FINE (phase 0), KEY, TEXT, ANDROID 1 and 2, TOUCH and TOUCH_MODE,
whatever FEATURES says; the phone takes no other input from it. Its TOUCH and TOUCH_MODE differ from the table: TOUCH always
says where the fingers are and the phone works out the gestures, TOUCH_MODE 1 on the picture as on the phone's own screen, 0 as a
touchpad. INPUT_MODE is 3 while the picture contains the pointer and 1 while the browser's own takes its place; then the phone also
sends the text `{"cursor":"data:image/png;base64,…","x":4,"y":4}`, the desktop's cursor and its hot spot in pixels of the picture.


| Type | Name | Payload |
|---|---|---|
| 20 | MOVE | i16 dx, i16 dy: relative pointer movement in the display's pixels |
| 25 | POSITION | u16 x, u16 y: where the pointer is, 0 to 65535 across and down the picture |
| 21 | BUTTON | u8 button (1 left, 2 middle, 3 right), u8 down |
| 22 | SCROLL | i16 dy, i16 dx in wheel steps, dy > 0 down |
| 33 | SCROLL_FINE | Only to a phone that said FEATURES bit 4, in place of SCROLL. i16 dy, i16 dx in 1/120 of a wheel step, dy > 0 down, then u8 phase: 0 a wheel (bare steps), 1 a trackpad gesture began, 2 it moved, 3 it ended, 4 the coast after the lift began, 5 it moved, 6 it ended. The phone scrolls X smoothly, passes the gesture to a Mac as a trackpad's, and gives an Android app whole steps |
| 34 | TOUCH | Only to a phone that said FEATURES bit 5, and only while INPUT_MODE is 2 (an Android app that takes touches), in place of POSITION and BUTTON from the touch screen. u8 action (MotionEvent's masked action: 0 down, 1 up, 2 move, 3 cancel, 5 another finger down, 6 a finger up), u8 the pointer index it is about, u8 n (1 to 10), then n times: u8 finger id, u16 x, u16 y, 0 to 65535 across and down the picture. Every finger down is in every frame, as in a MotionEvent; the one going up is still in its frame. The phone injects them as fingers on the display, so a game gets all of them (2026-11-17). When the mode leaves 2 or the picture goes, the receiver cancels the fingers still down |
| 35 | TOUCH_MODE | Only to a phone that said FEATURES bit 6, while INPUT_MODE is 0 or 2 (an Android app): u8 1 像平板, 0 像电脑, chosen in the receiver's handle. It is the phone's one choice for that app, as the phone's own button: the phone keeps it and both sides follow its INPUT_MODE. An app that cannot switch (RustDesk, with its own mouse) is answered with TOUCH_MODE, and the receiver then switches only itself until the mode changes (2026-11-17) |
| 23 | KEY | u16 Linux input key code, u8 down |
| 24 | TEXT | UTF-8 text from an input method, at most 4096 bytes |
| 27 | ANDROID | u8: 1 Back, 2 Home, 4 the switchboard (only when FEATURES bit 0 is set) |
| 10 | POINTER | Phone → browser. u8 1: the phone's touchpad took the pointer, the page hides the computer's until that moves |
| 9 | TIME | With `?debug`, and from a computer.  8 bytes of the browser's own; the phone answers with TIME: those 8 bytes, then u64 its clock in microseconds, the clock of the frames' timestamps |

Input goes where the phone's touchpad and keyboard go: the Termux desktop or the Android app on the display.

### Web display: video over WebRTC

TCP holds everything back while it repeats a lost packet. For a page that said `rtc`, the phone therefore moves the video, and only that, to
WebRTC (UDP, SRTP) soon after the stream started over the WebSocket. Signalling is JSON text on the same WebSocket:

1. Phone → browser: `{"rtc":"<SDP offer>"}`, one H.264 or H.265 track with the phone's only candidate, on the address the browser came to.
2. Browser → phone: `{"rtc":"<SDP answer>"}`. The profile it names is the browser's own: WebRTC compares names, decoders take any.
3. Once connected the phone goes on with a key frame, which has the codec config in front. Each frame's RTP timestamp is its timestamp × 9 / 100.
   For every frame sent this way the WebSocket carries a VIDEO_FRAME with flag bit 2 and no data, so the page knows what should arrive.
4. Browser → phone, at most once a second: `{"rtc":"slow"}` when over 5 % of the packets are lost or the picture is more than 250 ms behind: the bit rate goes down.
   `{"rtc":"stop"}` when frames were sent for 3 seconds and none could be decoded, or the browser refused the offer.

After `stop`, or when the connection fails, the video continues over the WebSocket from a key frame. There is one try per WebSocket connection.
Lost packets are repeated on request (NACK), a key frame is made on request (PLI). `/?tcp` keeps a page off WebRTC, for comparison.

## XDesk for a computer

A receiver with bit 7 of its codecs set is XDesk for a computer, or XDesk Receiver on a device that controls the phone. XDesk Receiver also sets bit 6: it is not a computer, so the phone connects to it only when it is chosen. It sends the input messages of the web display, as well as:

| Type | Name | Payload |
|---|---|---|
| 11 | ADDRESSES | Receiver → phone. UTF-8, comma-separated IPv4 addresses where this receiver can also be reached |
| 12 | CLIPBOARD | Both ways. The clipboard as UTF-8 text, at most 256 KiB, when it changes |
| 13 | APPS | Phone → receiver. Lines of key, tab, label: the apps it can switch to |
| 14 | INPUT_MODE | Phone → receiver. u8: 1 the display takes keys as the desktop does (X is connected and no Android app is on it: the Linux desktop, a Linux program, a Mac window, the switchboard), 0 Android apps, 2 (only to XDesk Receiver) an Android app that takes touches rather than a mouse, 3 (only from a phone that said FEATURES bit 3) as 1, and the picture contains a cursor: X driven by relative moves, a Mac re-encoded, the switchboard, the Dock. XDesk Receiver works as a touchpad with the phone's cursor unless it is 2. Where the picture has the cursor (0, 2, 3 with FEATURES bit 3, or a passed-through Mac), the receiver hides its own system pointer; in 1 the picture has none (the X cursor is hidden for the receiver's absolute placement, DISPLAY.md §8), and the receiver's own pointer shows. The browser page hides its pointer by the same rule, as it does while the phone's touchpad has it (POINTER) |
| 15 | IME_AREA | Phone → XDesk Receiver. u16: where the phone's input method begins, 0 to 65535 down the picture, 65535 while it is not showing. Looked at after taps and every second while it shows. There the receiver presses where the finger is, also as a touchpad |
| 35 | TOUCH_MODE | Phone → XDesk Receiver, only in answer to its TOUCH_MODE. u8 0: the app in front cannot switch 像电脑 / 像平板, the receiver switches only itself |
| 27 | ANDROID | Receiver → phone. u8: 1 Back, 2 Home, 3 ask for APPS, 4 open the switchboard on the display (the Launchpad, as the dock's "All" does), 5 one step of the app switcher (the phone's three-finger switch). 4 and 5 only when FEATURES bit 0 is set |
| 28 | CHOOSE | Receiver → phone. A key from APPS |
| 32 | KEYBOARD | Receiver → phone. u8: 1 a Mac keyboard: its Command arrives as KEY_LEFTMETA/RIGHTMETA (125/126), untranslated. Sent once per connection, only when FEATURES bit 1 is set |
| 29, 30, 31 | FILE_START, FILE_DATA, FILE_END | Both ways. A file's UTF-8 name, its bytes in chunks, and its end: saved in Downloads. An empty name drops what came of the file so far |

If the connection to such a receiver is lost the phone keeps the session for 8 seconds and connects again: to the address in use, then to the others.

## Extended video (receiver codecs bit 5)

A supporting phone sends a 13-byte VIDEO_FORMAT. Append a u32 epoch and a u8 direct flag
to the original eight bytes. Direct=1 means the receiver draws the Mac cursor. Both AVC
and HEVC may be desktop video or direct video. Legacy eight-byte formats retain their
old meaning. After the first extended format never switch back to legacy on that connection.

The phone and receiver derive a 256-bit AES key using HMAC-SHA256 with the UTF-8 token
as key and the UTF-8 string `xdesx-video-v1\n<phoneNonce>\n<receiverNonce>` as message,
using LF separators and no final LF. Before fragmentation, seal each access unit including
codec config using AES-GCM with a 128-bit tag. IV = u32 1 followed by a u64 counter starting
at 1. Never reset this counter across format or transport changes on a connection. AAD is
the 13-byte format followed by u64 PTS and u8 flags. The encoded data field becomes u64
counter, ciphertext, tag. All integers are big-endian. Reassemble and repair before verifying;
reject stale indices and failed authentication before decoding. This does not authenticate
the control channel, pairing, negotiation or audio, and older peers still use plaintext.

Type 48 from the receiver is u32 epoch and u8 status (1 first decoder output, 0 decoder
failure). Ignore stale epochs. Type 49 carries five u32 fields: epoch, mean microseconds
from complete frame to decoder output, render callback count for the window, cumulative
socket queue drops for this offer and estimated PCM backlog in ms. Render callbacks may
be coalesced or unavailable. They are not an end-to-end latency measurement.

Native macOS Screen Sharing in fullscreen starts on the local decoder. On a suitable key
frame forward Annex B video on TCP, pause the display encoder and wait for status 1 before
releasing the local decoder. A receiver may send type 50 OPTIONS (one byte) after OK.
Bit 0 allows verified UDP for direct video after first output and idle pulses on extended UDP
streams. Bit 1 accepts CURSOR_SHAPE and CURSOR_POSITION for the ordinary X desktop. Clear
the overlay on format changes. Older peers keep direct video on TCP and the X cursor in
the picture. Exit, overlay, resize, failed decoder or disconnect restores the desktop path.

For an idle source send a 24-byte UDP pulse at about 100 ms intervals. It carries the offer
cookie, the next u32 frame number and an increasing u32 pulse sequence. A pulse renews the
watchdog only after an accepted keyframe with an intact reference chain, matching cookie,
matching next frame and fresh sequence. It never advances frame counters or enters the codec.
A lost final frame, stale pulse or dead path still triggers recovery.

## Optional UDP video

Experimental xdesx receiver extension, protocol 2. Regular desktop video changes transport (AVC, plus HEVC with bit 5).
Pairing, control, input, audio and codec configuration stay on TCP. No change
to the WELCOME length. Old senders ignore bit 3. A sender must see bit 3 before offering UDP.
All multibyte fields below are big endian.

### Original negotiation over TCP (bit 3)

1. After OK, send VIDEO_FORMAT and a VIDEO_FRAME with the H.264 codec config on TCP.
   Bind the sending UDP socket on the TCP interface. Send type 40 OPEN (u32 unique offer ID,
   u16 UDP source port) and pause TCP video. Allow only one outstanding offer.
2. The receiver binds on the TCP local address and accepts only the TCP peer IP and offered
   port. Type 41 READY echoes the u32 ID, then u16 receiver port and a fresh 16-byte random
   cookie. Start frame 0 with an independent IDR. Send regular frames even on a still desktop
   (the existing 100 ms repeat suffices). Do not queue stale frames while awaiting READY.
3. Type 42 STOP (u32 ID, either direction) rejects or ends the matching offer. Ignore stale
   replies. If READY takes over 500 ms, the sender should send STOP and resume TCP from an
   IDR. On a receiver STOP, immediately resume TCP with an IDR. The receiver requests STOP on
   socket failure or 500 ms without a frame accepted by the decoder. Keep the TCP session alive.
   A TCP VIDEO_FRAME or VIDEO_FORMAT also ends UDP, joining the reader before decoder reuse.
   On resize, oversized video, codec change or suspension return to TCP. Renegotiate with a new ID.
4. Handle READY and STOP before any input-only filters, including in display-only mode.
   KEY_FRAME during UDP requests an immediate IDR and does not by itself prove congestion.
   Avoid automatic retry loops. A receiver cannot switch the sender back without sender support.

### Verified path and feedback (bits 3 and 4)

A new sender uses type 43 PROBE instead of OPEN, with the same fields. TCP video continues
during negotiation. The receiver replies with READY and waits for a 16-byte UDP datagram
equal to the cookie, from the agreed endpoint. The sender sends it twice. Only after matching
the cookie does the receiver return type 44 PATH_OK (u32 offer ID) on TCP. The sender then
requests a keyframe from the active source and writes type 45 START (u32 ID) on TCP
only when that independent picture is ready. The receiver must consume START
before feeding queued UDP video to its decoder. A pending probe never owns the decoder.
A new config, format or matching STOP cancels it. The sender abandons unconfirmed offers
after 950 ms and verified probes without a keyframe after another 850 ms with older receivers.
OPTIONS bit 4 advertises longer waits (2.2 s for path proof, then 3 s for an IDR).
Receivers allow 2.6 s for a cookie and 4 s from PATH_OK for START. The sender retries
the cookie twice and asks for up to three more IDRs, spaced beyond the Mac FIR throttle.
The encoder pump services pending retries even if the desktop is still. Failed attempts back off for 5, 10, 20, 40 and then 60 seconds, reset after
30 seconds of active UDP or on a new connection. A legacy OPEN retains the original handshake.

Ask for an IDR after 200 ms without decoder input. Stop after 500 ms without fresh fragments
or accepted video, or after 1500 ms of continuous fragments without an accepted frame
(2500 ms when recovering a blocked decoder).
Only after PROBE, the receiver sends the following TCP reports, including in display-only mode.

- 46 STATS: u32 active offer ID (0 for TCP), u32 decoder output fps in tenths, u32 mean
  and u32 maximum decode time in microseconds, then the receiver version name in UTF-8.
  Output windows are approximately two seconds. Decode time starts at codec input and
  ends at output release, not physical presentation.
- 47 HEALTH: seven u32 fields: offer ID, reason (0 periodic, 1 silent, 2 incomplete,
  3 decoder rejection, 4 socket error), accepted frames, repaired fragments, gap events,
  rejected frames and skipped dependent frames. Counters are deltas per two-second window
  or final partial window. A socket error may report zeros. Gap events are not packet counts.

The receiver advertises refresh rates above 60 only for a supported AVC size/rate, capped at
120. The phone checks its encoder before requesting that rate on Android 14 or newer.

### Private RTP payload

RTP v2 fixed 12-byte header, no CSRC, padding or extension. Dynamic PT 96 for data,
97 for optional XOR repair. Increment sequence per packet. Use a 90 kHz timestamp, one
per access unit, marker on last data fragment. SSRC is bytes 4–7 of the cookie (zero-based).
The receiver orders by frame and fragment, independent of sequence and marker. This private
format carries the exact bytes of a TCP VIDEO_FRAME after its PTS and flags, not RFC 6184.

| Offset | Field |
| --- | --- |
| 12 | 16 bytes of READY cookie |
| 28 | u32 frame ID starting at 0, increment once per access unit, wrapping |
| 32 | u32 original byte count, 1 to 2 MiB inclusive |
| 36 | u64 original presentation time in microseconds |
| 44 | u16 fragment index starting at 0, or first index of repair group |
| 46 | u8 flags, 2 for IDR or 0 for dependent frames |
| 47 | u8 reserved, zero |
| 48 | 1152 bytes per fragment except the final data fragment, which has exactly the remaining bytes |

At most 1200 UDP payload bytes. Each optional repair packet covers one aligned group
of eight data fragments (or fewer at the end). XOR the group bytewise, zero-padding the
last short fragment. Send repair promptly, accounting for it in the bitrate budget.
A complete frame never waits for parity. The five-slot window uses an 8–20 ms gap budget.
A separate socket reader feeds a bounded queue. After 60 clean frames the budget shrinks
by 2 ms. A partial picture keeps the full 20 ms budget until a newer frame arrives,
and a missing frame restores 20 ms. After unrepaired loss or decoder rejection,
skip dependent frames and request a key frame at most once per 150 ms (250 ms for Mac direct).
A UDP delta frame can wait 6 ms plus one 26 ms retry for a codec input buffer. With
ongoing fragments and a real input timeout, the receiver may reset its decoder once
after 750 ms without progress, retaining the configuration. Recovery extends the
1.5 s deadline to 2.5 s. Active silence times out after 500 ms. A validated idle pulse extends this to 1 s
until fresh fragments arrive. The receiver begins requesting a keyframe after 500 ms of idle silence. A terminal HEALTH
reason 3 suppresses new UDP probes until a new video format or connection.
After startup, four consecutive inputs with at least eight pictures pending or
sustained delay at a depth of three or more can trigger an IDR request. Eight outputs
at 65 ms or three at 140 ms count as sustained. Preserve encoded references during
a backlog. Skip stale decoded outputs only when newer pictures are available.
Cancel the flush if the queue recovers before the IDR. Otherwise reapply configuration
at the IDR, with a three-second cooldown. On Mac direct, a pending delta followed
by a pause can request two refreshes, spaced at least 550 ms apart. Sparse
updates share the limit. A newer delta may retry after four seconds. Eight
consecutive deltas no more than 65 ms apart or four seconds of inactivity
restore the original allowance. Loss and decoder rejection remain independent.
The Mac reader also services refreshes during RTP silence. After a confirmed
handoff the phone sends FIR without also requesting a full framebuffer update.
DIAGNOSTICS (51) accompanies TIMING. Six big-endian u32 values carry the format ID,
then connection totals for input retries, input timeouts, decoder resets, skipped
decoded outputs and authentication failures. No retransmission in v1.

Beta 8 adds PLAYBACK (54) to extended video timing reports. Seven big-endian
32-bit integers carry the format ID, count of UDP decoder rejection episodes,
duration in ms of the last completed wait for a key after rejection, AudioTrack
underruns (-1 if unavailable), dropped audio blocks over budget, write errors
and effective track buffer ms. The remainder is the decoder name (up to 96 UTF-8 bytes).
Audio counters restart when the track is replaced. Decoder counters are per connection.
Older receivers omit this message and older Android senders ignore it.
Beta 9 adds PIPELINE (55), eight big-endian 32-bit integers. These are the format ID,
codec input and render callback rates in tenths of a frame per second (-1 when
callbacks are unavailable), pending pictures, cumulative tail refresh attempts,
projector mode (0 ordinary, 1 fast output, 2 fast output with 120 operating rate
requested), cumulative estimated dry events and temporary audio reserve in ms.
The MS AVC profile falls back to the existing settings on configuration failure.
In wireless Android fullscreen, peers advertising DESKTOP_CURSOR can also display
the app pointer via the existing shape and position messages. The phone keeps only
the latest coordinates and restores native input for game passthrough, a rejected
route or a display change. Local HDMI displays keep the original route.
Source FPS counts complete Mac pictures arriving at the phone. The sender separately
logs offered pictures and successful writes, including quiet intervals. The rates
use local windows, not synchronized clocks, and cannot measure panel latency.

The cookie separates sessions. It does not provide encryption or integrity against an observer.
Use on trusted networks only.

Run the receiver JVM tests with `./gradlew :receiver:testDebugUnitTest`. Before release,
test a legacy sender, both control modes, UDP blocked, loss bursts, resize, a still desktop,
Mac transitions and reconnect on real devices. Compare input-to-display latency and readability
against TCP at the same encoder settings. The receiver's decode log alone cannot measure this.

## Embedded Moonlight media (1.0.1-beta.6)

The Xdesx pairing, cursor, input, video format, authenticated video envelope and
first-picture status remain in use. This requires an Xdesx peer. A stock GameStream
client cannot initiate the Xdesx session. The receiver's Moonlight switch applies
on the next connection. The old protocol remains available with the switch off,
with older peers, and when native libraries are unavailable.

OPTIONS bit 2 advertises Moonlight video and bit 3 advertises Opus. A type 52
MOONLIGHT_PROBE has the same payload and path validation as type 43. Only send it
for extended authenticated video with verified UDP and idle support. An unconfirmed
older probe may be canceled by STOP when OPTIONS arrives. START still waits for
a keyframe. If the IDR is late, continue TCP and keep Moonlight eligible. Two transport
failures within 30 seconds temporarily select compatibility for 30 seconds. Expiry
does not interrupt a working stream. Active failures still resume TCP at a keyframe.

Each 1200-byte datagram has the 16-byte verified cookie followed by a 1184-byte
Moonlight RTP packet. The 16-byte extended RTP and 16-byte NV header leave 1152
bytes per data shard. Frame numbers start at 1. Sequence numbers start at 0.
The 8-byte Sunshine short frame header includes frame type and final shard length.
Next come u64 big-endian original PTS in microseconds and the sealed access unit.
The exact PTS and IDR flag are authenticated by the existing video envelope.
Moonlight Host computes 20% Reed-Solomon parity using nanors, up to 255 total
shards per block and four blocks per picture. Extremely large frames use zero
parity or return to TCP beyond the four-block limit. Moonlight Common C reorders
and repairs shards before opening the authenticated payload. The idle pulse
counts completed frame numbers. IDR recovery is requested over Xdesx control.

A source change keeps the control connection and audio alive. The receiver holds
the prior display while staging new configuration until a matching independent
picture arrives. Compatible surface decoders are flushed and reused at that
boundary. The Mac relay forwards compressed access units, with the local decoder
kept until first output is acknowledged. A fresh UDP probe can run during that
first TCP picture. Oversized Mac modes leave desktop transport intact.

Opus data type 53 carries the same timestamp as AUDIO_DATA followed by one 5 ms
48 kHz stereo low-delay Opus frame. It shares the ordered TCP audio path and
AUDIO_FORMAT describes its PCM output. Type 4 remains supported. Clearing bit 3
requests PCM fallback. Audio and control still require a trusted network.

### Beta 10 scheduling

The wire format stays unchanged. After UDP activation each offer owns one writer
for encryption, fragmentation, parity, socket sends and idle pulses. Control and
audio keep TCP ordering, as do video warm-up and TCP fallback. Closing an offer
revokes its queue before closing its socket. A failed writer returns to TCP at a
fresh keyframe. The sender queues up to five pictures plus the in-flight frame,
and an IDR supersedes pending pictures. The minimum interval between sends is
15 ms up to 60 fps. Above 60 fps it is one frame period minus 2 ms for scheduler
jitter, using at most 120 fps. The desktop uses the active encoder rate and Mac
passthrough uses the receiver rate. Run `CHECK_CADENCE=1 sh receiver/check/run.sh`
to measure the queue with a synthetic source and a no-op transport.
Overflow or a delta older than 90 ms invalidates the unsent chain. After the
current write finishes the producer requests a key, retrying at most every 750 ms
until it arrives. Frame numbers are allocated only on the writer.

The sender reports peak queue depth, peak wait of transmitted pictures in ms,
and the number discarded before transmission per reporting window. These counts
are independent of UDP losses and decoded output drops. During confirmed Mac
passthrough, repeated downstream FIRs share a 700 ms interval. Upstream reference
loss keeps the 250 ms path. After sustained motion a pending tail waits 180 ms
instead of 100 ms before requesting a refresh. The receiver combines pending
pointer moves between visibility or shape changes. For Moonlight, a frame already
a refresh late can bypass the extra presentation hold on any decoder.

Opus remains 5 ms per packet. Back-to-back reads are paced about 4 ms apart before
encoding, outside the TCP lock. The phone's capture and send threads and receiver
playback thread request audio priority when allowed by the system.

### Mac audio passthrough (beta.12)

OPTIONS bit 5 accepts type 56 MAC_AUDIO after AUDIO_FORMAT and a confirmed direct
video epoch. A TCP payload contains a u32 epoch, u64 first-sample PTS in µs, a
byte (1 for a shared sender-report clock, 0 for arrival timing), and one 1–4096
byte AAC-ELD/SBR access unit (48 kHz stereo, 480 samples, ASC f8 e6 51 34 e0 00).
This replaces the phone mix during Mac fullscreen playback. Video stays on its
negotiated transport. Type 56 uses the existing audio channel, without the video
AEAD wrapper. When both RTCP clocks are available the sender maps the Mac audio
and picture timestamps to the same phone timeline. With no recent mapping the
receiver uses arrival timing and excludes these samples from synchronization stats.

A format change or ordinary Opus/PCM ends the direct audio run. The receiver
clears bit 5 via OPTIONS if decoding fails or falls behind. Older peers keep
their existing audio path. The sender also resumes the mix if no direct audio
arrives for 200 ms or the fullscreen session ends.

Type 57 AV_SYNC reports eight big-endian 32-bit values per interval: epoch,
mode (1 arrival, 2 shared clock using playback head, 3 shared clock using hardware
timestamp), sample count, signed mean audio lateness in µs, mean absolute error
in µs, peak absolute error in µs, count within ±20 ms, and adjusted PCM frames.
The receiver compares estimated audio playout for a picture PTS to its frame-rendered
timestamp. Zero samples means no observation. Downstream speaker and panel delays
are outside this measurement.

### Separate Mac audio and cursor timing (beta.13)

The phone resends AUDIO_FORMAT after a receiver reconnect if capture is active.
OPTIONS bit 6 allows type 58 AUDIO_START in place of type 56. This TCP message
carries epoch (u32), random audio run (u64), unit sequence starting at 1 (u32),
first-sample PTS (u64), clock flag (u8) and the original AAC unit. Type 58 works
throughout playback if the dedicated audio path is unavailable. A new run or
format replaces the previous decoder and closes its socket.

Type 59 AUDIO_FEEDBACK travels back over control TCP and contains epoch, run,
UDP port (u16), sequence (i32), recovered and missing counts (u32 each). Sequence
-1 advertises a port. A GCM-protected probe carries the bitwise complement
of the current sequence. Only an echo of that value confirms the probe. Until then the phone keeps sending type 58. The receiver
acknowledges every four datagrams in beta.14 (six in beta.13). After 180 ms
without feedback the sender returns to TCP independently of video transport.
Beta.14 keeps sending TCP units while retrying the authenticated probe after
0.5, 1, 2 and then 4 seconds. A new echo is required. The run, counters and
decoder survive transport changes. After an idle
source gap of at least 90 ms the phone probes again before judging feedback stale.

Audio uses the video envelope with separate counters and an AES key derived by
HMAC-SHA256 with the session video key over ASCII xdesx-audio-v1 followed by the
big-endian epoch and run. The envelope uses epoch and run as format, and zero PTS
and flags. The encrypted body contains the sequence and one or two units. Each
unit has a u64 PTS, u8 clock flag, u16 length and AAC bytes. The current unit comes
first and the preceding unit follows when both fit in 1200 bytes. The common
sequence suppresses duplicates across transports and allows single-loss recovery.

For mapped audio the receiver adjusts the video scheduling limit between 56 and
112 ms from rendered-frame feedback and applies a bounded timing correction.
This is a ceiling, not a constant delay. The audio reserve tracks decoded-unit
gaps. Type 57 can append the u32 hold ceiling in ms for type 58 runs.

OPTIONS bit 7 accepts type 60 CURSOR_TIME, a five-byte position followed by epoch
and a phone monotonic u64 timestamp in ns. For a sampled move actually applied
on the UI thread, type 61 CURSOR_ACK echoes both fields and appends the local UI
dispatch time (u32 µs). The phone measures the full round trip from submission
through UI dispatch and acknowledgement. These measurements exclude panel scanout.

### Linux audio (beta.14)

After the original one-byte OPTIONS, an Opus receiver sends a two-byte OPTIONS
with the same first byte and bit 0 of the second byte set. A subsequent one-byte
OPTIONS revokes the extension. Without it the phone keeps the original mixer.
On desktop video, type 62 LINUX_AUDIO uses the type 58 envelope and type 59
feedback with one stereo 48 kHz Opus packet per 5 ms. The same dedicated UDP
channel, sequence, redundancy and authenticated probes apply. A format change
ends the run. Mac direct video still uses AAC.

The phone consumes 240 stereo frames per capture tick from a bounded Linux
PCM queue, mixing Android audio with saturation. Linux credits follow this
consumer instead of a second AudioTrack. The clock flag is set while Linux
audio is active. The first-sample PTS uses the phone monotonic display clock.
The receiver uses the end of the decoded block to estimate playout, as for AAC.
AV_SYNC modes 4 and 5 indicate Linux with play-head or hardware timing.
These are transport estimates, without browser, panel or speaker calibration.
The cursor overlay is independent. During desktop interaction the receiver
caps additional video hold at 16 ms, then returns gradually to the media clock.
