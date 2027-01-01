"""Exercise the Android FIFO wire format and the XWindows command client on the same server."""
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


def wait_for(predicate):
    deadline = time.monotonic() + 8
    while not predicate():
        if time.monotonic() >= deadline:
            raise TimeoutError(predicate)
        time.sleep(.01)


def check(root):
    queue, work = root / "queue", root / "工作 目录"
    work.mkdir()
    script = root / "xdesk-launch"
    source = (Path(__file__).resolve().parents[2] / "main/assets/linux/xdesk-launch").read_text()
    if "D=/tmp/xdesk-launch" not in source:
        raise ValueError("Update the isolated launcher path before running this test")
    script.write_text(source.replace("D=/tmp/xdesk-launch", 'D="$LAB/queue"')
                      .replace("/usr/local/bin/", '"$LAB"/'))
    env = dict(PATH=f"{root}:/usr/bin:/bin", LAB=str(root), HOME=str(root))

    def tool(name, body):
        path = root / name
        path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
        path.chmod(0o700)

    if not shutil.which("setsid", path=env["PATH"]):
        tool("setsid", 'exec "$@"')
    if not shutil.which("timeout", path=env["PATH"]):
        tool("timeout", 'shift; exec "$@"')
    tool("record", r'''
        printf '%s|%s|%s|%s|%s|%s|%s\n' "$$" "$PWD" "${DESKTOP_STARTUP_ID-}" "$2" \
            "${XDESK_DESKTOP_APP-}" "${TERMINAL-}" "${SIZE-}" >> "$LAB/$1.out"
    ''')
    tool("xfce4-terminal", 'test "$1" = -x; shift; export TERMINAL="$GTK_IM_MODULE"; exec "$@"')
    tool("xdesx-profiles", 'exec record profile "$1"')
    tool("xdesx-run", '''
        test "$1 $2 $3" = "--app desktop:$XDESK_DESKTOP_APP --"
        test "$XDESK_APP_SESSION" = "$$"
        shift 3; exec "$@"
    ''')
    tool("xdesx-size-launch", r'''
        if [ "$1" = check ]; then
            case "$3" in *confirm) exit 0 ;; esac
            printf '%s\n' "$2" "$3" "$4" "$5" > "$LAB/preflight"
            while [ ! -f "$LAB/continue" ]; do sleep .01; done
            echo SIZE_WINDOW_OPEN; exit 1
        fi
        test "$1" = run; export SIZE="$3"; shift 3; exec "$@"
    ''')

    def notify(key):
        fd = os.open(queue / "req", os.O_WRONLY | os.O_NONBLOCK)
        try:
            msg = (key + "\n").encode()
            written = os.write(fd, msg)
            assert written == len(msg)
        finally:
            os.close(fd)

    def request(key, term="0", mode="", size=""):
        fields = ["start-" + key, term, str(work), f"record {key} '你好 world'",
                  "demo.desktop", mode, size, "App Class"]
        (queue / (key + ".req")).write_text("\n".join(fields) + "\n", encoding="utf-8")
        notify(key)

    def result(key, arg="你好 world", app="demo.desktop", terminal="", size=""):
        response, out = queue / (key + ".pid"), root / (key + ".out")
        wait_for(lambda: response.exists() and out.exists() and out.stat().st_size)
        pid = int(response.read_text())
        assert pid > 0 and not (queue / (key + ".req")).exists()
        assert out.read_text() == f"{pid}|{work}|start-{key}|{arg}|{app}|{terminal}|{size}\n", key

    cmd = ["sh", str(script)]
    server = subprocess.Popen(cmd + ["--serve"], env=env, stdin=subprocess.DEVNULL)
    try:
        wait_for((queue / "req").is_fifo)
        notify("")
        (root / "invalid.req").write_text("\n0\n\nrecord invalid bad\n")
        notify("../invalid")
        (queue / "empty.req").touch()
        notify("empty")
        (queue / "partial.req").write_text("only one line\n")
        notify("partial")
        request("blocked", size="120 125 revision 96")
        wait_for((root / "preflight").exists)
        # All writers must be able to submit while the first preflight is still running.
        batch = [f"batch-{i}" for i in range(12)]
        with ThreadPoolExecutor(4) as pool:
            list(pool.map(request, batch))
        notify(batch[0])  # A repeated ID may not start a second program.
        assert not list(queue.glob("*.pid"))
        (root / "continue").touch()
        for key in batch:
            result(key)
        assert (root / "preflight").read_text().splitlines() == [
            "demo.desktop", "120 125 revision 96", "App Class", "record blocked '你好 world'"]
        assert (queue / "blocked.pid").read_text() == "!SIZE_WINDOW_OPEN\n"
        assert not (root / "blocked.out").exists()
        assert not (queue / "empty.pid").exists() and not (queue / "partial.pid").exists()
        assert (root / "invalid.req").is_file() and not (root / "invalid.pid").exists()
        request("profile", mode="edit-profile")
        result("profile", arg="desktop:demo.desktop", app="")
        request("terminal", term="1", size="120 125 revision 96 confirm")
        result("terminal", terminal="xdesx", size="120 125 revision 96 confirm")
        reply = subprocess.check_output(cmd + ["", "0", "", "record old client"], env=env,
                                        text=True, timeout=8)
        old = root / "old.out"
        wait_for(lambda: old.exists() and old.stat().st_size)
        pid = old.read_text().split("|")[0]
        assert reply == f"pid {pid}\n"
        result(batch[0])
    finally:
        (root / "continue").touch()
        server.terminate()
        server.wait(timeout=5)


with tempfile.TemporaryDirectory() as directory:
    check(Path(directory).resolve())


def check_panel_requests():
    """Every launch the panel writes must pass the app's list of accepted panel actions."""
    import re
    main = Path(__file__).resolve().parents[2] / "main"
    runtime = (main / "java/com/termux/x11/XdesxRuntime.java").read_text()
    accepted = re.search(r'line\.matches\("(action \(.*?\))"\)\) \{\n\s*menu\.selected\("action"', runtime).group(1)
    panel = (main / "assets/xdesx/panel-launcher.h").read_text()
    for written in ('"linux-at-%u-%s"', '"linux-full-"', '"linux-profile-"'):
        assert written in panel, written
    app = "0123456789abcdef" * 2
    window = re.search(r'!line\.matches\("(\[0-9a-f\]\{32\} [^"]+)"\)', runtime).group(1)
    for target in ("5", "hdmi:5", "mac-0123abcd", "win:mac-0123abcd", "hdmi:mac-0123abcd"):
        assert re.fullmatch(window, app + " " + target), target
    for target in ("win:5", "win:hdmi:mac-0123abcd", "win:mac-invalid", "win:"):
        assert not re.fullmatch(window, app + " " + target), target
    assert re.fullmatch(accepted, "action x-active-changed-" + app)
    assert not re.fullmatch(accepted, "action x-active-changed-" + app + "0")
    for action in ("linux-" + app, "linux-at-4294967295-" + app, "linux-full-" + app, "linux-profile-" + app):
        assert re.fullmatch(accepted, "action " + action), action
    for action in ("linux-at--" + app, "linux-at-12345678901-" + app, "linux-at-1-" + app + "0"):
        assert not re.fullmatch(accepted, "action " + action), action


check_panel_requests()
print("xdesk-launch FIFO, command client and panel launch requests ok")
