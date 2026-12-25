# SPDX-License-Identifier: GPL-3.0-only
import importlib.machinery
import importlib.util
import os
import sys
import json
import base64
import hmac
import struct
from pathlib import Path
import tempfile
import time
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
        self.probe = self.shared / ".xdesx-probe-v1"
        paths = patch.multiple(client, SHARE=self.shared, PROBE=self.probe, PAIR=self.root / "open-v1.json")
        paths.start()
        self.addCleanup(paths.stop)

    def test_discovery_does_not_advertise_unavailable_actions(self):
        self.shared.rmdir()
        caps = client.capabilities()
        self.assertEqual(caps["commands"], ["doctor", "apps [filter]"])
        self.assertFalse(any(caps["android"][k] for k in ("appControl", "screenshots")))
        with self.assertRaisesRegex(client.Error, "ANDROID_PROBE_OFFLINE"):
            client.probe()

    def test_stale_marker(self):
        self.probe.mkdir()
        marker = self.probe / "ready"
        marker.touch()
        self.assertIn("workspace probe", client.capabilities()["commands"])
        old = time.time() - 60
        os.utime(marker, (old, old))
        self.assertFalse(client.ready())

    def test_probe_rejects_bad_reply_and_removes_request(self):
        self.probe.mkdir()
        (self.probe / "ready").touch()
        with patch.object(client.uuid, "uuid4") as generate:
            generate.return_value.hex = "a" * 32
            (self.probe / ("reply-" + "a" * 32)).write_bytes(b"released 0")
            with self.assertRaisesRegex(client.Error, "ANDROID_PROBE_FAILED"):
                client.probe()
        self.assertFalse(list(self.probe.glob("probe-*")))

    def test_share_exclusive(self):
        src = self.root / "report.txt"
        src.write_bytes(b"hello")
        self.assertEqual(client.share(src)["bytes"], 5)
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
            result = client.apps("测试", 1)
        self.assertEqual(result["count"], 2)
        self.assertTrue(result["truncated"])
        self.assertEqual(result["items"][0]["id"], "b.desktop")
        self.assertFalse((self.root / "executed").exists())

    def test_android_routes(self):
        for args, request in [
            (["android", "apps", "绘图", "--offset", "30"], {"op": "apps", "filter": "绘图", "offset": 30}),
            (["open", "org.example.draw"], {"op": "open", "app": "org.example.draw", "query": ""}),
            (["input", "w", "v", "8", "新文件"], {"op": "input", "session": "w", "rev": "v", "ref":8, "text":"新文件"}),
            (["open", "xhs", "中文搜索"], {"op": "open", "app": "xhs", "query": "中文搜索"}),
            (["scroll", "w", "v", "3"], {"op": "next", "session": "w", "ref": 3, "rev": "v"}),
            (["scroll", "w", "v", "4", "prev"], {"op": "prev", "session": "w", "ref": 4, "rev": "v"}),
            (["click", "w", "v", "1"], {"op": "click", "session": "w", "ref": 1, "rev": "v"}),
            (["back", "w", "v"], {"op": "back", "session": "w", "rev": "v"}),
            (["close", "w"], {"op": "close", "session": "w"}),
        ]:
            with patch.object(sys, "argv", ["xdesx", *args]), patch.object(client, "android") as call:
                client.main()
                call.assert_called_once_with(request)

    def test_private_pairing_required(self):
        client.PAIR.write_text("{}")
        client.PAIR.chmod(0o644)
        with patch.object(client.socket, "create_connection") as net:
            with self.assertRaisesRegex(client.Error, "INVALID_PAIRING"):
                client.android({"op": "status"})
            net.assert_not_called()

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
