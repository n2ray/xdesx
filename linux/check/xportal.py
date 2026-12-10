#!/usr/bin/env python3
"""One FileChooser request over the desktop portal, made and cancelled by the same client.

The portal hands a request to the program that asked for it: every other bus name is refused ("Unmatched caller"), so a
check that opens the dialog with one gdbus and cancels it with the next one proves nothing about either end. This
speaks the whole exchange on one connection, in the order a program does:

  open      OpenFile: the request object path, then the dialog on screen
  close     Request.Close (what a program calls to take back a dialog it opened): the dialog gone, Response back
  escape    Escape pressed into the dialog (what a person does with the Cancel button): the same

Both cancellations are run, so a request that cannot be taken back and a dialog whose Cancel does nothing are told
apart. Facts come out as key=value lines; the last one is "verdict=". Exit 0 when the exchange held. It installs
nothing and writes nothing; it needs python3-gi, which the gate installs as a test tool.

  xportal.py cancel close|escape
"""
import os
import subprocess
import sys
import time

import gi

gi.require_version("Gio", "2.0")
gi.require_version("GLib", "2.0")
from gi.repository import Gio, GLib

PORTAL = "org.freedesktop.portal.Desktop"
PORTAL_PATH = "/org/freedesktop/portal/desktop"
TOKEN = "xdeskcheck"
CLASS = "xdg-desktop-portal"
PROBE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "xprobe.py")


def run(*command):
    return subprocess.run(command, capture_output=True, text=True).stdout


def chooser():
    """The chooser's window id, or None. The backend is the only program that names itself so, and it has two windows
    with that class: a 10x10 one it only mothers the dialog with, and the dialog. The dialog is the viewable one."""
    for line in run("xwininfo", "-root", "-tree").splitlines():
        stripped = line.strip()
        if stripped.startswith("0x") and CLASS in stripped:
            window = stripped.split()[0]
            if "IsViewable" in run("xwininfo", "-id", window):
                return window
    return None


class Request:
    """The Response signal of one request object, as the calling program would hear it."""

    def __init__(self, connection, path):
        self.response = None
        connection.signal_subscribe(PORTAL, "org.freedesktop.portal.Request", "Response", path, None,
                                   Gio.DBusSignalFlags.NONE, self.on_response)

    def on_response(self, connection, sender, path, interface, signal, parameters):
        self.response = parameters.unpack()[0]

    def wait(self, seconds):
        deadline = time.time() + seconds
        context = GLib.MainContext.default()
        while self.response is None and time.time() < deadline:
            context.iteration(False)
            time.sleep(0.02)
        return self.response


def call(connection, path, interface, method, parameters, timeout=30):
    return connection.call_sync(PORTAL, path, interface, method, parameters, None,
                                Gio.DBusCallFlags.NONE, timeout, None)


def main(argv):
    if len(argv) != 3 or argv[1] != "cancel" or argv[2] not in ("close", "escape"):
        sys.stderr.write(__doc__)
        return 2
    how = argv[2]
    connection = Gio.bus_get_sync(Gio.BusType.SESSION, None)

    options = {"handle_token": GLib.Variant("s", TOKEN), "multiple": GLib.Variant("b", False)}
    try:
        reply = call(connection, PORTAL_PATH, "org.freedesktop.portal.FileChooser", "OpenFile",
                     GLib.Variant("(ssa{sv})", ("", "Open", options)))
    except GLib.Error as error:
        # In the portal's own words: no portal on the bus, no FileChooser on it, or an option it refuses.
        print("openfile=refused: %s" % " ".join(error.message.split()))
        print("verdict=the portal did not take a request")
        return 1
    handle = reply.unpack()[0]
    request = Request(connection, handle)
    print("request=%s" % handle)

    dialog = None
    deadline = time.time() + 15
    while time.time() < deadline and dialog is None:
        dialog = chooser()
        if dialog is None:
            time.sleep(0.25)
    if dialog is None:
        print("dialog=none")
        print("verdict=the portal took the request but no chooser window was mapped within 15 s")
        return 1
    print("dialog=%s" % dialog)

    started = time.time()
    if how == "close":
        try:
            call(connection, handle, "org.freedesktop.portal.Request", "Close", GLib.Variant("()", ()))
            print("close=accepted")
        except GLib.Error as error:
            # The portal's own words, in full: "Unmatched caller" is a request asked for by another program.
            print("close=refused: %s" % " ".join(error.message.split()))
            print("verdict=the portal refused to end its own request, so the dialog cannot be taken back")
            return 1
    else:
        subprocess.run(["python3", PROBE, "activate", dialog], check=False)
        time.sleep(0.3)
        if subprocess.run(["python3", PROBE, "key", "Escape"]).returncode != 0:
            print("escape=not sent")
            return 1
        print("escape=sent")

    while time.time() - started < 5 and chooser() == dialog:
        time.sleep(0.1)
    gone = chooser() != dialog
    print("dialog_gone=%s" % ("yes" if gone else "no"))
    # The portal's Request.Close says it plainly: "A Response signal will not be emitted in this case." Escape is the
    # other way round: the dialog answers the call, and that answer is what the program has been waiting for.
    response = None if how == "close" else request.wait(5)
    print("response=%s" % ("none" if response is None else response))
    print("after_ms=%d" % int((time.time() - started) * 1000))
    if how == "close":
        if gone:
            print("verdict=the request ended: the dialog is gone (a closed request gets no Response, by the spec)")
            return 0
        print("verdict=the dialog stayed on screen")
        return 1
    if gone and response is not None:
        print("verdict=the request ended: the dialog is gone and the program was answered, Response(%s)" % response)
        return 0
    print("verdict=%s" % ("the dialog stayed on screen" if not gone
                          else "the dialog closed but the portal never answered the program"))
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
