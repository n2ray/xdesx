# SPDX-License-Identifier: GPL-3.0-only
"""Run the hardware path without capturing any windows or opening a socket."""
import struct
import subprocess
import sys
import time

start = time.monotonic()
raw = subprocess.check_output([sys.argv[1], 'compare', '120', '4'], timeout=12)
elapsed = time.monotonic()-start
pts = []
video = bytearray()
i = 0
while i < len(raw):
    size, stamp = struct.unpack_from('>Iq', raw, i)
    i += 12
    assert 4 < size <= min(len(raw)-i, 2100000)
    assert raw[i:i+4] == b'\x00\x00\x00\x01'
    assert not pts or stamp > pts[-1]
    pts.append(stamp)
    video.extend(raw[i:i+size])
    i += size
assert i == len(raw) and 3.8 < elapsed < 9
slow = sum(t < 2000000 for t in pts)
assert 105 <= slow <= 120 and 205 <= len(pts)-slow <= 240
count = subprocess.check_output(['ffprobe', '-v', 'error', '-f', 'h264', '-count_frames',
    '-select_streams', 'v:0', '-show_entries', 'stream=width,height,nb_read_frames',
    '-of', 'csv=p=0', '-'], input=video, timeout=10)
assert count.strip().decode() == '768,784,'+str(len(pts))
print('768x784 hardware chart decoded:', slow, len(pts)-slow, 'elapsed', round(elapsed, 2))
