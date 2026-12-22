"""Run xdesk-session --audio with isolated sockets and disposable guest programs."""
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time


SOURCE = (Path(__file__).resolve().parents[2] / "main/assets/linux/xdesk-session").read_text()


def check(case):
    with tempfile.TemporaryDirectory(dir="/tmp") as tmp:
        lab = Path(tmp)
        runtime = lab / "runtime-xdesk"
        pulse = runtime / "pulse"
        runtime.mkdir()
        if case == "existing":
            pulse.mkdir()
            pulse.chmod(0o755)
            (pulse / "keep").touch()
        elif case == "blocked":
            (lab / "other").mkdir()
            (lab / "other").chmod(0o755)
            pulse.symlink_to(lab / "other")
        # A socket that exists but does not answer must not pass the readiness check.
        if case in ("stale", "stalled", "delayed"):
            pulse.mkdir(mode=0o700)
            with socket.socket(socket.AF_UNIX) as sock:
                sock.bind(str(pulse / "native"))
        with socket.socket(socket.AF_UNIX) as sock:
            sock.bind(str(runtime / "pipewire-0"))

        def tool(name, body):
            path = lab / name
            path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
            path.chmod(0o700)

        if case != "existing":
            (lab / "wireplumber.conf").write_text("  policy = {\n  }\n")
        tool("wireplumber", 'echo "$*" > "$LAB/wp-args"')
        for name in ("getent", "pipewire"):
            tool(name, ":")
        for name in ("xdesk-audiod", "xdesk-camera"):
            tool(name, 'touch "$LAB/' + name + '.started"')
        tool("pactl", r'''
            echo "$1" >>"$LAB/queries"
            case "$1" in
                info)
                    test -S "$XDG_RUNTIME_DIR/pulse/native" || { touch "$LAB/early"; exit 1; }
                    if [ "$CASE" = stalled ]; then exec sleep 15; fi
                    test -f "$LAB/serving" ;;
                set-default-source)
                    test "$2" = xdesk-mic
                    if [ "$CASE" = mic-stalled ]; then exec sleep 15; fi ;;
            esac
        ''')
        tool("pipewire-pulse", r'''
            echo started >>"$LAB/starts"
            test -d "$XDG_RUNTIME_DIR/pulse" || { touch "$LAB/race"; exit 1; }
            case "$CASE" in
                retry) if [ ! -f "$LAB/retried" ]; then touch "$LAB/retried"; exit 1; fi ;;
                dead) exit 1 ;;
                stale|stalled) exec sleep 15 ;;
                delayed) sleep 1 ;;
            esac
            exec python3 -c '
import os, socket, time
from pathlib import Path
s = socket.socket(socket.AF_UNIX)
# Replace a dead socket in one step: between a removal and a bind the session could query a path that is gone.
native = os.environ["XDG_RUNTIME_DIR"] + "/pulse/native"
s.bind(native + ".new")
s.listen()
os.rename(native + ".new", native)
Path(os.environ["LAB"], "serving").touch()
time.sleep(15)'
        ''')
        if case == "existing":
            saved = lab / ".local/state/wireplumber/default-nodes"
            saved.parent.mkdir(parents=True)
            saved.write_text("default.configured.audio.source=preferred\n")
        script = lab / "session"
        assert "export XDG_RUNTIME_DIR=/tmp/runtime-xdesk" in SOURCE
        isolated = SOURCE.replace("/tmp/", tmp + "/").replace("/usr/local/bin/", tmp + "/")
        if case in ("stale", "stalled"):
            # Shorten only the failure deadline. Exercise the real timeout on a hung client.
            isolated = isolated.replace('[ "$i" -lt 150 ]', '[ "$i" -lt 25 ]')
        isolated = isolated.replace("/usr/share/wireplumber/wireplumber.conf", str(lab / "wireplumber.conf"))
        script.write_text(isolated.replace("/etc/xdesk/", tmp + "/"))
        env = dict(PATH=f"{lab}:/usr/bin:/bin", LAB=tmp, HOME=tmp, CASE=case)
        proc = subprocess.Popen(["sh", script, "--audio"], env=env, start_new_session=True)
        try:
            assert proc.wait(timeout=12) == 0
            ready = case in ("fresh", "existing", "retry", "mic-stalled", "delayed")
            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                queries = (lab / "queries").read_text().splitlines() if (lab / "queries").exists() else []
                if ((lab / "xdesk-camera.started").exists() and (lab / "xdesk-audiod.started").exists()
                        and (not ready or "subscribe" in queries)):
                    break
                time.sleep(.02)
            assert (lab / "xdesk-camera.started").exists()
            assert (lab / "xdesk-audiod.started").exists()
            assert (lab / "wp-args").read_text().strip() == ("" if case == "existing" else "--profile=policy")
            assert not (lab / "early").exists()
            assert not (lab / "race").exists()
            starts = (lab / "starts").read_text().count("started") if (lab / "starts").exists() else 0
            assert starts == {"retry": 2, "dead": 2, "blocked": 0}.get(case, 1), starts
            assert ("subscribe" in queries) == ready, queries
            assert ("set-default-source" in queries) == (ready and case != "existing"), queries
            if case in ("stale", "stalled"):
                assert 1 <= queries.count("info") <= 5, queries
            if case == "delayed":
                assert queries.count("info") >= 2, queries
            if ready:
                assert "info" in queries
                assert pulse.stat().st_mode & 0o777 == 0o700
            if case == "existing":
                assert (pulse / "keep").exists()
            if case == "blocked":
                assert pulse.is_symlink() and (lab / "other").stat().st_mode & 0o777 == 0o755
        finally:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
        print(f"audio session {case} ok")


for scenario in ("fresh", "existing", "retry", "dead", "stale", "delayed", "stalled", "mic-stalled", "blocked"):
    check(scenario)
