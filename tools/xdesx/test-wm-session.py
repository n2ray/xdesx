"""Exercise the desktop shell and its real lock, stdin and readiness handshake on a Unix host."""
import fcntl
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time

# The developer trial, what each start of the window manager does, the mode the panel must see.
CASES = [
    ("", ["ready"], "layers"),
    ("layers", ["ready"], "layers"),
    ("render", ["ready"], "layers"),
    ("wm", ["ready"], "wm"),
    ("", ["exit", "ready"], "layers"),
    ("", ["malformed", "ready"], "layers"),
    ("", ["hang", "ready"], "layers"),
    ("", ["exit", "hang", "ready"], "wm"),
    ("", ["exit", "exit", "exit"], None),
    ("wm", ["exit"], None),
]


def desktop_child(name):
    if name == "xdesx-window":
        assert sys.argv[1:] == ["--check-display"]
        return
    if name == "xdesx-panel":
        Path("panel-env").write_text(os.environ["XDESX_WM_MODE"] + " " + os.environ.get("XDESX_WM_START_FAILED", ""))
    if name == "xdesx-wm":
        # A timed-out process must be gone before the next one even starts.
        owner = open("wm.lock", "w")
        fcntl.flock(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with open("starts", "a+") as starts:
            starts.seek(0)
            turn = len(starts.readlines())
            starts.write(" ".join(sys.argv[1:]) + "\n")
        action = os.environ["ACTIONS"].split(",")[turn]
        if action == "exit":
            sys.exit(1)
        if action != "hang":
            os.write(3, (action + "\n").encode())
            os.close(3)
    Path(name).write_text(str(os.getpid()))
    signal.pause()


def check(root, trial, actions, mode):
    run = root / "run"
    # What beta.28 and earlier saved has no say any more, and neither has a stale inherited mode.
    (root / "config").mkdir()
    (root / "config/xdesx-wm-compat").touch()
    (run / "xdesx-wm-once").touch()
    env = dict(os.environ, XDG_RUNTIME_DIR=str(run), TMPDIR=str(root), ACTIONS=",".join(actions),
               XDESX_WM_TRIAL=trial, XDESX_WM_MODE="stale", XDESX_WM_START_FAILED="1")
    shell = ["/bin/sh", "session.sh"]
    with subprocess.Popen(shell, cwd=root, env=env, stdin=subprocess.PIPE) as session:
        try:
            deadline = time.monotonic() + 10
            while not (root / "xdesx-panel").exists() and session.poll() is None:
                assert time.monotonic() < deadline, (trial, actions)
                time.sleep(.02)
            layers = ["--layers --ready-fd 3"] * 2 if trial != "wm" else []
            assert (root / "starts").read_text().splitlines() == (layers + ["--ready-fd 3"])[:len(actions)]
            assert not list(root.glob("xdesx-wm.*"))
            if mode:
                fallback = "1" if trial != "wm" and mode == "wm" else ""
                assert (root / "panel-env").read_text() == mode + " " + fallback
                duplicate = subprocess.run(shell, cwd=root, env=env, stdin=subprocess.DEVNULL, timeout=2)
                assert duplicate.returncode != 0 and len((root / "starts").read_text().splitlines()) == len(actions)
        finally:
            session.stdin.close()
            try:
                session.wait(timeout=3)
            except subprocess.TimeoutExpired:
                session.terminate()
                raise
        # Without a window manager there is no desktop: the app reports the failed start.
        assert (session.returncode == 0) == bool(mode) and not (run / "desktop").exists()
        assert (root / "xdesx-panel").exists() == bool(mode)
    print("ok", trial or "default", *actions)


def main():
    source = Path(__file__).resolve().parents[2] / "lorie-app/src/main/assets/xdesx/session.sh"
    for case in CASES:
        with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as bus:
            root = Path(tmp)
            (root / "run").mkdir()
            bus.bind(str(root / "run/bus"))
            # Only app_process uses an absolute Android path. All other executables
            # are already resolved relative to the runtime prefix.
            (root / "session.sh").write_text(source.read_text().replace("/system/bin/app_process", '"$PWD/bin/app_process"'))
            for name in ("bin/app_process", "bin/dbus-daemon", "bin/xdesx-window", "bin/xdesx-wm", "bin/xdesx-panel"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(f"#!{sys.executable}\n" + Path(__file__).read_text())
                path.chmod(0o700)
            check(root, *case)


if __name__ == "__main__":
    role = Path(sys.argv[0]).name
    if role == "test-wm-session.py":
        main()
    else:
        desktop_child(role)
