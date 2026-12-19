# SPDX-License-Identifier: GPL-3.0-or-later
"""Member 1 dashboard server tests: loopback-only binding, no external bind
flag, case-name resolution and the X-Aletheia POST guard."""

import json
import os
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "dashboard"))
import server  # noqa: E402


def make_case(root: Path, name: str) -> Path:
    case_dir = root / name
    case_dir.mkdir(parents=True)
    db = sqlite3.connect(case_dir / "case.db")
    db.execute(
        "CREATE TABLE cases (case_id TEXT, examiner TEXT, created_at TEXT, "
        "root TEXT, chain_algo TEXT)"
    )
    db.execute("CREATE TABLE evidence (id TEXT, case_id TEXT)")
    db.execute("CREATE TABLE custody (seq INTEGER, case_id TEXT)")
    db.execute(
        "INSERT INTO cases VALUES (?,?,?,?,?)",
        ("CASE-1", "Examiner", "2026-12-16T12:00:00Z", str(case_dir), "B"),
    )
    db.commit()
    db.close()
    return case_dir


class ServerTests(unittest.TestCase):
    def test_dashboard_binds_only_to_loopback(self):
        class FakeServer:
            address = None

            def __init__(self, address, handler):
                FakeServer.address = address

            def serve_forever(self):
                pass

            def server_close(self):
                pass

        with tempfile.TemporaryDirectory() as root:
            with patch.object(server, "ThreadingHTTPServer", FakeServer):
                with patch.object(
                    sys, "argv", ["server.py", "--cases-root", root, "--port", "18484"]
                ):
                    self.assertEqual(server.main(), 0)
        self.assertEqual(FakeServer.address, ("127.0.0.1", 18484))

    def test_external_bind_argument_is_rejected(self):
        script = str(Path(server.__file__).resolve())
        result = subprocess.run(
            [sys.executable, script, "--bind", "0.0.0.0"],
            capture_output=True,
            text=True,
            timeout=5,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unrecognized arguments", result.stderr)

    def test_case_list_and_resolution(self):
        with tempfile.TemporaryDirectory() as root:
            make_case(Path(root), "CASE-1")
            make_case(Path(root), "CASE-2")
            items = server.case_list(root)
            self.assertEqual([c["name"] for c in items], ["CASE-1", "CASE-2"])
            self.assertEqual(items[0]["case_id"], "CASE-1")
            resolved = server.resolve_case(root, "CASE-1")
            self.assertEqual(os.path.realpath(resolved), os.path.realpath(Path(root) / "CASE-1"))

    def test_unknown_or_traversal_case_is_rejected(self):
        with tempfile.TemporaryDirectory() as root:
            other = tempfile.TemporaryDirectory()
            try:
                make_case(Path(other.name), "CASE-OUTSIDE")
                for bad in ("", "../" + Path(other.name).name, "missing", ".."):
                    with self.subTest(name=bad):
                        with self.assertRaises(ValueError):
                            server.resolve_case(root, bad)
            finally:
                other.cleanup()

    def test_post_guard_requires_x_aletheia_and_local_host(self):
        class FakeHandler(server.Handler):
            def __init__(self, headers):
                self.headers = headers
                self.sent = []

            def _json(self, code, payload):
                self.sent.append((code, payload))

        good = {"Host": "127.0.0.1:8484", "X-Aletheia": "1"}
        self.assertTrue(FakeHandler(good)._post_ok())

        missing = {"Host": "127.0.0.1:8484"}
        f = FakeHandler(missing)
        self.assertFalse(f._post_ok())
        self.assertEqual(f.sent[-1][0], 403)

        remote = {"Host": "evil.example", "X-Aletheia": "1"}
        self.assertFalse(FakeHandler(remote)._post_ok())

        bad_origin = dict(good, Origin="http://evil.example")
        self.assertFalse(FakeHandler(bad_origin)._post_ok())


if __name__ == "__main__":
    unittest.main()
