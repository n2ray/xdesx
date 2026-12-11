#!/usr/bin/env python3
"""Stand-in for xdesx (the app) on a machine without a phone: consumes the guest's sound device at 48 kHz against the
wall clock, the way AudioTrack consumes against the DAC, and feeds the microphone socket when asked.

It speaks the protocol in linux/audio/README.md. Every period it receives is written to a WAV, and lateness against
the wall clock is reported: a period that arrives later than the DAC would have needed it is an underrun, which is the
one thing the device must not do.

    python3 fake-audio.py --seconds 10 --out /tmp/received.wav [--latency 25000] [--trace]

In an isolated PipeWire (its own runtime dir, so xdesx's real graph is not touched):

    export XDG_RUNTIME_DIR=/tmp/fake-audio-rt; mkdir -p $XDG_RUNTIME_DIR; chmod 700 $XDG_RUNTIME_DIR
    pipewire & wireplumber &
    ./xdesx-audiod &
    python3 fake-audio.py --seconds 10 --out /tmp/received.wav &
    pw-play -v /tmp/tone.wav        # or paplay, or mpv: any client of the "xdesx" sink
"""
import argparse
import math
import os
import socket
import struct
import sys
import threading
import time
import wave

MSG_HELLO, MSG_PCM, MSG_MIC, MSG_BYE = 1, 2, 3, 4
MSG_CREDIT, MSG_LAT, MSG_RESET, MSG_ROUTE = 1, 2, 3, 4

AUDIO_SOCK = "/tmp/xdesx-audio.sock"
MIC_SOCK = "/tmp/xdesx-mic.sock"


class App:
    def __init__(self, args):
        self.args = args
        self.sock = None
        self.period_frames = 0
        self.frames = 0
        self.wav_frames = 0
        self.wav = None
        self.mic_stop = None
        self.arrivals = []
        self.gaps = 0
        self.max_late = 0.0
        self.late_total = 0.0
        self.silent = 0
        self.nonsilent = 0

    # ---- plumbing -------------------------------------------------------------------------------------
    def connect_audio(self, deadline):
        while time.monotonic() < deadline:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(AUDIO_SOCK)
                self.sock = s
                return True
            except OSError:
                time.sleep(0.1)
        return False

    def send(self, kind, param=0, payload=b""):
        self.sock.sendall(struct.pack("<II", kind, param) + payload)

    def recv_exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise EOFError
            buf += chunk
        return buf

    def recv_msg(self):
        kind, param = struct.unpack("<II", self.recv_exact(8))
        # Only HELLO and PCM carry a payload; MIC's param is its state (0/1). Reading a length there pulls one byte
        # out of the next message and every message after it is noise - the device then waits for a credit that
        # never comes (linux/audio/README.md).
        payload = self.recv_exact(param) if kind in (MSG_HELLO, MSG_PCM) and param else b""
        return kind, param, payload

    # ---- microphone -----------------------------------------------------------------------------------
    def mic_start(self):
        if self.mic_stop is not None:
            return
        stop = threading.Event()
        self.mic_stop = stop

        def run():
            rate, chunk = 48000, 480
            phase = 0.0
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(MIC_SOCK)
                minute = time.monotonic()
                sent = 0
                while not stop.is_set():
                    # 10 ms of 440 Hz at -12 dBFS: what a headset microphone would look like to the guest
                    data = bytearray()
                    for _ in range(chunk):
                        data += struct.pack("<h", int(8000 * math.sin(phase)))
                        phase = (phase + 2 * math.pi * 440 / rate) % (2 * math.pi)
                    s.sendall(bytes(data))
                    sent += chunk
                    # keep to real time: the guest expects the microphone at its own rate
                    due = minute + sent / rate
                    while time.monotonic() < due and not stop.is_set():
                        time.sleep(0.001)
                s.close()
            except OSError as e:
                print(f"mic: {e}", file=sys.stderr)
            print("mic: closed", file=sys.stderr)

        threading.Thread(target=run, daemon=True).start()

    def mic_stop_now(self):
        if self.mic_stop is not None:
            self.mic_stop.set()
            self.mic_stop = None

    # ---- the clock ------------------------------------------------------------------------------------
    def run(self):
        t0 = time.monotonic()
        if not self.connect_audio(t0 + 10):
            print("no sound device: is xdesx-audiod running?", file=sys.stderr)
            return 2
        kind, n, hello = self.recv_msg()
        if kind != MSG_HELLO:
            print(f"expected HELLO, got {kind}", file=sys.stderr)
            return 2
        words = hello.decode().split()
        rate, channels, fmt, self.period_frames = int(words[1]), int(words[2]), words[3], int(words[4])
        print(f"device: {rate} Hz, {channels} ch, {fmt}, period {self.period_frames} frames", file=sys.stderr)
        if rate != 48000 or channels != 2 or fmt != "s16le":
            print("unexpected format", file=sys.stderr)
            return 2
        period_bytes = self.period_frames * channels * 2
        self.wav = wave.open(self.args.out, "wb")
        self.wav.setnchannels(channels)
        self.wav.setsampwidth(2)
        self.wav.setframerate(rate)

        # Prime the way AudioTrack does: its capacity is three periods, paused, then play.
        prime = 3
        self.send(MSG_CREDIT, prime * self.period_frames)
        self.send(MSG_LAT, self.args.latency)
        for _ in range(prime):
            kind, n, payload = self.recv_msg()
            while kind == MSG_MIC:          # the device may say something about the microphone at any time
                if n:
                    self.mic_start()
                else:
                    self.mic_stop_now()
                kind, n, payload = self.recv_msg()
            if kind != MSG_PCM:
                print(f"expected PCM while priming, got {kind}", file=sys.stderr)
                return 2
            self.write_audio(payload)

        clock = time.monotonic()
        due = clock
        end = clock + self.args.seconds
        last_lat = 0.0
        while time.monotonic() < end:
            now = time.monotonic()
            if now < due:
                time.sleep(min(due - now, 0.02))
                continue
            # Ask for the period the DAC will want next, then wait for it: a credit is granted before the read, and
            # the read blocks exactly as AudioTrack's write does when the track is full.
            self.send(MSG_CREDIT, self.period_frames)
            try:
                kind, n, payload = self.recv_msg()
            except EOFError:
                print("device went away", file=sys.stderr)
                break
            arrived = time.monotonic()
            late = arrived - due
            self.arrivals.append(late)
            self.max_late = max(self.max_late, late)
            if late > 0.002:
                self.gaps += 1
                self.late_total += late
            if kind == MSG_MIC:
                if n:
                    self.mic_start()
                else:
                    self.mic_stop_now()
                if arrived < due:
                    due = arrived
                continue
            if kind != MSG_PCM:
                continue
            self.write_audio(payload)
            due += self.period_frames / rate
            if arrived - self.args.latency / 1e6 > last_lat + 0.25:
                self.send(MSG_LAT, self.args.latency)
                self.send(MSG_ROUTE, len(b"phone speaker"), b"phone speaker")
                last_lat = arrived

        self.mic_stop_now()
        self.wav.close()
        n = len(self.arrivals)
        over = sorted(self.arrivals)[int(n * 0.95)] if n else 0
        print(f"periods {n}, gaps>2ms {self.gaps}, max late {self.max_late * 1000:.2f} ms, "
              f"p95 late {over * 1000:.2f} ms, silent periods {self.silent}, played {self.frames} frames",
              file=sys.stderr)
        return 0 if self.gaps <= self.args.max_gaps else 1

    def write_audio(self, payload):
        if self.wav_frames < self.args.wav_seconds * 48000:
            self.wav.writeframes(payload)
            self.wav_frames += len(payload) // 4
        self.frames += len(payload) // 4
        if payload.count(0) == len(payload):
            self.silent += 1
        else:
            self.nonsilent += 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=10)
    ap.add_argument("--out", default="/tmp/fake-audio.wav")
    ap.add_argument("--latency", type=int, default=25000, help="µs the app would report")
    ap.add_argument("--max-gaps", type=int, default=0, help="periods that may arrive late")
    ap.add_argument("--wav-seconds", type=float, default=60,
                    help="seconds kept in the WAV (a long run needs the numbers, not a 300 MB file)")
    ap.add_argument("--trace", action="store_true")
    args = ap.parse_args()
    return App(args).run()


if __name__ == "__main__":
    sys.exit(main())
