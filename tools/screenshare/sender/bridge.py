# SPDX-License-Identifier: GPL-3.0-only
"""One chart via an existing adb connection. This bridge cannot capture a window."""
import os
import socket
import subprocess as sp
import sys
import time
from pathlib import Path

adb = ['adb', '-s', os.environ['ANDROID_SERIAL'], 'reverse']
remote = 'tcp:38471'
with socket.socket() as server:
    server.bind(('127.0.0.1', 0))
    server.listen(1)
    local = 'tcp:'+str(server.getsockname()[1])
    sp.run(adb+['--no-rebind', remote, local], check=True, timeout=10)
    try:
        print('chart ready', flush=True)
        server.settimeout(360)
        client, _ = server.accept()
        with client:
            client.settimeout(6)
            client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            if client.recv(1) != b'\x01':
                raise ValueError('wrong chart client')
            start = time.monotonic()
            with sp.Popen([str(Path(sys.argv[1]).resolve()), 'compare', '120', '12'],
                          stdout=sp.PIPE, bufsize=0) as sender:
                try:
                    while True:
                        block = sender.stdout.read(65536)
                        if not block:
                            break
                        client.sendall(block)
                    if sender.wait(timeout=3):
                        raise RuntimeError('chart encode failed')
                    client.sendall(bytes(4))
                finally:
                    if sender.poll() is None:
                        sender.terminate()
            print('chart seconds', round(time.monotonic()-start, 3), flush=True)
    finally:
        lines = sp.check_output(adb+['--list'], text=True, timeout=10).splitlines()
        if any(line.split()[-2:] == [remote, local] for line in lines):
            sp.run(adb+['--remove', remote], check=True, timeout=10)
