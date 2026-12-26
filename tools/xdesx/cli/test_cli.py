# SPDX-License-Identifier: GPL-3.0-only
import importlib.machinery
import importlib.util
import os
import json
import base64
import hmac
import struct
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

loader = importlib.machinery.SourceFileLoader("client", str(Path(__file__).with_name("xdesx")))
client = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(client)


class ClientTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.shared = self.root / "shared"
        self.shared.mkdir()
        paths = patch.multiple(client, SHARE=self.shared, PAIR=self.root / "open-v1.json")
        paths.start()
        self.addCleanup(paths.stop)

    def test_share_exclusive(self):
        src = self.root / "report.txt"
        src.write_bytes(b"hello")
        self.assertEqual(client.share(src), src.name)
        src.write_bytes(b"changed")
        with self.assertRaisesRegex(client.Error, "ALREADY_EXISTS"):
            client.share(src)
        self.assertEqual((self.shared / src.name).read_bytes(), b"hello")

    def test_share_rejects_hidden_files_directories_and_links(self):
        hidden = self.root / ".private"
        hidden.touch()
        link = self.root / "link"
        link.symlink_to(hidden)
        for src in (hidden, link, self.shared):
            with self.assertRaisesRegex(client.Error, "EXPECTED_VISIBLE_REGULAR_FILE"):
                client.share(src)
        self.assertFalse(list(self.shared.iterdir()))

    def test_linux_entries(self):
        sys = self.root / "sys"
        home = self.root / "home"
        for root in (sys, home):
            (root / "applications").mkdir(parents=True)
        for name in ("a", "b", "c"):
            (sys / "applications" / (name + ".desktop")).write_text(
                "[Desktop Entry]\nType=Application\nName=Demo\nName[zh_CN]=测试\n"
                f"Exec=touch {self.root}/executed\n")
        (home / "applications/a.desktop").write_text("[Desktop Entry]\nHidden=true\n")
        with patch.dict(os.environ, XDG_DATA_HOME=str(home), XDG_DATA_DIRS=str(sys)):
            result = client.linux_apps("测试")
        self.assertEqual([app["id"] for app in result], ["b.desktop", "c.desktop"])
        self.assertFalse((self.root / "executed").exists())

    def test_requests(self):
        for args, request in [
            (["status"], {"op": "status"}),
            (["open", "org.example.draw"], {"op": "open", "app": "org.example.draw", "url": "", "image": False}),
            (["open", "a.b", "--url", "geo:1,2"], {"op": "open", "app": "a.b", "url": "geo:1,2", "image": False}),
            (["see", "w", "--wait", "成功", "--wait", "失败"],
             {"op": "see", "session": "w", "all": False, "image": False, "wait": ["成功", "失败"]}),
            (["see", "w", "--all"], {"op": "see", "session": "w", "all": True, "image": False}),
            (["click", "w", "8"], {"op": "click", "session": "w", "ref": 8, "hold": False}),
            (["click", "w", "8,120", "--hold"], {"op": "click", "session": "w", "points": [[8, 120]], "hold": True}),
            (["drag", "w", "8,120", "8,20", "90,20"],
             {"op": "drag", "session": "w", "points": [[8, 120], [8, 20], [90, 20]], "hold": False}),
            (["type", "w", "8", "新文件"], {"op": "type", "session": "w", "ref": 8, "text": "新文件"}),
            (["key", "w", "enter"], {"op": "key", "session": "w", "key": "enter"}),
            (["scroll", "w"], {"op": "scroll", "session": "w", "prev": False}),
            (["scroll", "w", "--prev"], {"op": "scroll", "session": "w", "prev": True}),
            (["scroll", "w", "4", "--prev"], {"op": "scroll", "session": "w", "ref": 4, "prev": True}),
            (["back", "w"], {"op": "back", "session": "w"}),
            (["show", "w"], {"op": "show", "session": "w"}),
            (["close", "w"], {"op": "close", "session": "w"}),
        ]:
            with patch.object(client, "android", return_value={}) as call:
                client.main(args)
                call.assert_called_once_with(request)

    def test_show_file_goes_to_the_desktop(self):
        page = self.root / "page.html"
        page.touch()
        with patch.object(client, "android", return_value={}) as call:
            client.main(["show", str(page)])
            call.assert_called_once_with({"op": "file", "path": str(page.resolve())})

    def test_show_linux_app(self):
        with patch.object(client, "android", return_value={}) as call, \
                patch.object(client, "linux_apps", return_value=[{"id": "gimp.desktop"}]):
            self.assertEqual(client.main(["show", "gimp.desktop"]), {"shown": "gimp.desktop"})
            call.assert_called_once_with({"op": "file", "path": "gimp.desktop"})
            with self.assertRaisesRegex(client.Error, "NO_LINUX_APP"):
                client.main(["show", "gone.desktop"])

    def test_open_with_a_file(self):
        src = self.root / "报告 1.txt"
        src.write_text("hello")
        for _ in range(2):  # the same file again is no conflict
            with patch.object(client, "android", return_value={}) as call:
                client.main(["open", "a.b", "--file", str(src), "--as", "Notes"])
                call.assert_called_once_with({"op": "open", "app": "a.b", "url": "", "file": src.name, "as": "Notes", "image": False})
        self.assertEqual((self.shared / src.name).read_text(), "hello")

    def test_picture_is_a_private_file_also_of_a_failure(self):
        answer = {"session": "w", "jpeg": base64.b64encode(b"jpeg").decode()}
        with patch.dict(os.environ, XDG_CACHE_HOME=str(self.root)):
            for result in (client.save_picture(dict(answer)), client.save_picture(client.Error("END", dict(answer)).answer)):
                self.assertNotIn("jpeg", result)
                self.assertEqual(Path(result["image"]).read_bytes(), b"jpeg")
                self.assertEqual(Path(result["image"]).stat().st_mode & 0o077, 0)

    def test_apps_without_the_phone(self):
        with patch.object(client, "linux_apps", return_value=[{"id": str(n)} for n in range(50)]):
            result = client.apps("")
        self.assertEqual((result["androidError"], len(result["linux"]), result["linuxMore"]), ("ANDROID_OFFLINE", 40, 10))

    def test_private_pairing_required(self):
        client.PAIR.write_text("{}")
        client.PAIR.chmod(0o644)
        with patch.object(client.socket, "create_connection") as net:
            with self.assertRaisesRegex(client.Error, "INVALID_PAIRING"):
                client.android({"op": "status"})
            net.assert_not_called()

    def test_switched_off_is_not_offline(self):
        client.PAIR.write_text('{"owner":"xdesx-android-v1","off":true}')
        client.PAIR.chmod(0o600)
        with self.assertRaisesRegex(client.Error, "PLATFORM_OFF"):
            client.android({"op": "status"})
        with patch.object(client, "linux_apps", return_value=[{"id": "a"}]):
            self.assertEqual(client.apps(""), {"android": [], "androidError": "PLATFORM_OFF", "linux": [{"id": "a"}]})

    def test_authenticated_exchange(self):
        key = bytes(range(32))
        client.PAIR.write_text(json.dumps({"port": 23232, "key": base64.b64encode(key).decode()}))
        client.PAIR.chmod(0o600)
        challenge = b"x"*32 + b"y"*32
        def mac(tag, data=b""):
            return hmac.digest(key, bytes([tag]) + challenge + data, "sha256")
        raw = b'{"api":1,"busy":false}'
        for scenario in ("valid", "wrong-server", "wrong-answer", "truncated"):
            with patch.object(client.os, "urandom", return_value=b"x"*32), patch.object(client.socket, "create_connection") as connect:
                sock = connect.return_value.__enter__.return_value
                sock.recv.side_effect = [b"y"*32, mac(2 if scenario=="wrong-server" else 1),
                    struct.pack(">I", len(raw)), raw[:5], b"" if scenario=="truncated" else raw[5:],
                    mac(1 if scenario=="wrong-answer" else 3, raw)]
                if scenario == "valid":
                    self.assertEqual(client.android({"op":"status"}), json.loads(raw))
                    payload = b'{"op":"status"}'
                    sock.sendall.assert_called_with(struct.pack(">I",len(payload)) + payload + mac(2,payload))
                else:
                    with self.assertRaisesRegex(client.Error, {"wrong-server":"INVALID_SERVER",
                            "wrong-answer":"INVALID_RESPONSE", "truncated":"ANDROID_DISCONNECTED"}[scenario]):
                        client.android({"op":"status"})
                    if scenario == "wrong-server":
                        sock.sendall.assert_called_once_with(b"x"*32)
