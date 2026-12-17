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


def desktop_child(name):
    trial = os.environ["TRIAL"].replace("persistent-", "layers-").replace("auto-", "layers-").replace("lab-", "layers-").replace("single-", "").replace("render-", "layers-")
    if name == "xdesx-panel":
        assert bool(os.environ.get("XDESX_WM_START_FAILED")) == (trial in ("exit","malformed","hang","layers-exit","layers-hang"))
    expected_mode = {"ready":"wm", "layers-ready":"layers"}.get(trial) if name == "xdesx-panel" else None
    assert os.environ.get("XDESX_WM_MODE") == expected_mode
    if name == "xdesx-window":
        assert sys.argv[1:] == ["--check-display"]
        return
    if name in ("xfwm4", "xdesx-wm"):
        owner = open("wm.lock", "w")
        # A timed-out process must be gone before the fallback even starts.
        fcntl.flock(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
    if name == "xfwm4":
        assert sys.argv[1:] == ["--compositor=on"]
    Path(name).write_text(str(os.getpid()))
    if name == "xdesx-wm":
        args = ["--ready-fd", "3"]
        if trial.startswith("layers-"):
            args.insert(0, "--layers")
            trial = trial.removeprefix("layers-")
        assert sys.argv[1:] == args
        if trial == "exit":
            sys.exit(1)
        if trial != "hang":
            os.write(3, (trial + "\n").encode())
            os.close(3)
    signal.pause()


def check(root, trial):
    run = root / "run"
    request = run / "xdesx-wm-once"
    preference = root / "config/xdesx-wm"
    if trial.startswith("persistent-"):
        preference.parent.mkdir()
        preference.write_text("layers\n")
    elif trial and not trial.startswith(("auto-","lab-","single-","render-")):
        request.write_text("layers\n" if trial.startswith("layers-") else "")
    # Even a stale inherited mode must not expose the test on the fallback desktop.
    env = dict(os.environ, XDG_RUNTIME_DIR=str(run), TMPDIR=str(root), TRIAL=trial, XDESX_WM_MODE="layers")
    (root/"config").mkdir(exist_ok=True)
    env.update(XDESX_WM_AUTO="1" if trial.startswith("auto-") else "0",
               XDESX_WM_TRIAL="layers" if trial.startswith("lab-") else "wm" if trial.startswith("single-") else
                               "render" if trial.startswith("render-") else "")
    shell = ["/bin/sh", "session.sh"]
    with subprocess.Popen(shell, cwd=root, env=env, stdin=subprocess.PIPE) as session:
        try:
            wm = "xdesx-wm" if trial in ("ready", "layers-ready", "persistent-ready","auto-ready","lab-ready","single-ready","render-ready") else "xfwm4"
            deadline = time.monotonic() + 6
            while not ((root / wm).exists() and (root / "xdesx-panel").exists()):
                assert session.poll() is None and time.monotonic() < deadline, trial
                time.sleep(.02)
            assert (root / "xdesx-wm").exists() == bool(trial)
            assert (root / "xfwm4").exists() == (wm == "xfwm4")
            assert (root/"config/xdesx-wm-compat").exists()==(trial in ("persistent-exit","persistent-hang","auto-exit"))
            assert preference.exists() == (trial == "persistent-ready")
            assert not request.exists() and not list(root.glob("xdesx-wm.*"))
            # A second launch cannot consume a request meant for the next desktop.
            request.touch()
            duplicate = subprocess.run(shell, cwd=root, env=env, stdin=subprocess.DEVNULL, timeout=2)
            assert duplicate.returncode != 0 and request.exists()
            request.unlink()
        finally:
            session.stdin.close()
            if session.poll() is None:
                try:
                    session.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    session.terminate()
                    raise
        assert session.returncode == 0 and not (run / "desktop").exists()
    print("ok", trial or "default")


def main():
    source = Path(__file__).resolve().parents[2] / "lorie-app/src/main/assets/xdesx/session.sh"
    for trial in ("", "ready", "exit", "malformed", "hang", "layers-ready", "layers-exit",
                  "persistent-ready", "persistent-exit", "persistent-hang", "auto-ready", "auto-exit", "lab-ready","lab-exit","single-ready","single-exit","render-ready","render-exit"):
        with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as bus:
            root = Path(tmp)
            (root / "run").mkdir()
            bus.bind(str(root / "run/bus"))
            # Only app_process uses an absolute Android path. All other executables
            # are already resolved relative to the runtime prefix.
            (root / "session.sh").write_text(source.read_text().replace("/system/bin/app_process", '"$PWD/bin/app_process"'))
            for name in ("bin/app_process", "bin/dbus-daemon", "bin/xdesx-window", "lib/xfce4/xfconf/xfconfd",
                         "bin/xdesx-wm", "bin/xfwm4", "bin/xdesx-panel"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(f"#!{sys.executable}\n" + Path(__file__).read_text())
                path.chmod(0o700)
            check(root, trial)


if __name__ == "__main__":
    role = Path(sys.argv[0]).name
    if role == "test-wm-session.py":
        main()
    else:
        desktop_child(role)
