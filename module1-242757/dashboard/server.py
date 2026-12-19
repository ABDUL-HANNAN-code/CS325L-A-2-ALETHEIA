#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ALETHEIA OS local workstation server (web dashboard).

Bind address defaults to 127.0.0.1. There is no external dependency and no
authentication layer: this is a single-examiner, local-only dashboard. POST
requests must carry the X-Aletheia header, which prevents cross-site form
submissions from driving the backend.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "report"))
try:
    from report import build_report, render_html  # noqa: E402
except ImportError:  # server.py invoked from beside report.py
    from .report import build_report, render_html  # type: ignore # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STATIC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static")
CASES_ROOT = os.path.join(ROOT, "cases")
BIN = os.environ.get("ALETHEIA_BIN") or os.path.join(ROOT, "build", "aletheia")


def find_binary() -> str:
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return BIN
    found = shutil.which("aletheia")
    return found or BIN


def case_dirs(root: str) -> dict[str, str]:
    out: dict[str, str] = {}
    if not os.path.isdir(root):
        return out
    for entry in os.scandir(root):
        if entry.is_dir() and os.path.isfile(os.path.join(entry.path, "case.db")):
            out[entry.name] = entry.path
    return out


def resolve_case(root: str, name: str) -> str:
    dirs = case_dirs(root)
    if name not in dirs:
        raise ValueError(f"unknown case: {name}")
    path = os.path.realpath(dirs[name])
    if not path.startswith(os.path.realpath(root) + os.sep):
        raise ValueError("case path escapes cases root")
    return path


def case_list(root: str) -> list[dict]:
    items = []
    for name, path in sorted(case_dirs(root).items()):
        try:
            conn = sqlite3.connect(f"file:{os.path.join(path, 'case.db')}?mode=ro", uri=True)
            conn.row_factory = sqlite3.Row
            row = conn.execute("SELECT * FROM cases LIMIT 1").fetchone()
            ev = conn.execute("SELECT COUNT(*) FROM evidence").fetchone()[0]
            cu = conn.execute("SELECT COUNT(*) FROM custody").fetchone()[0]
            conn.close()
            items.append({
                "name": name,
                "case_id": row["case_id"] if row else name,
                "examiner": row["examiner"] if row else "",
                "created_at": row["created_at"] if row else "",
                "chain_algo": row["chain_algo"] if row else "A",
                "evidence": ev,
                "custody": cu,
            })
        except sqlite3.Error:
            continue
    return items


def read_progress(case_dir: str) -> dict:
    path = os.path.join(case_dir, "runtime", "progress.json")
    try:
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError):
        return {"status": "idle", "percent": 0}


def run_cmd(args: list[str], timeout: int = 3600) -> dict:
    try:
        proc = subprocess.run(
            args, capture_output=True, text=True, timeout=timeout, cwd=ROOT
        )
        return {
            "ok": proc.returncode == 0,
            "code": proc.returncode,
            "stdout": proc.stdout[-8000:],
            "stderr": proc.stderr[-8000:],
        }
    except subprocess.TimeoutExpired:
        return {"ok": False, "code": -1, "stdout": "", "stderr": "operation timed out"}
    except OSError as exc:
        return {"ok": False, "code": -1, "stdout": "", "stderr": str(exc)}


class Handler(BaseHTTPRequestHandler):
    server_version = "AletheiaWorkstation/1.0"
    cases_root = CASES_ROOT

    def log_message(self, fmt, *args):
        sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))

    # -- helpers -----------------------------------------------------
    def _send(self, code: int, body: bytes, ctype: str = "application/json",
              extra: dict | None = None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        if extra:
            for k, v in extra.items():
                self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def _json(self, code: int, payload: dict):
        self._send(code, json.dumps(payload).encode("utf-8"))

    def _host_ok(self) -> bool:
        host = (self.headers.get("Host") or "").split(":")[0].lower()
        return host in ("127.0.0.1", "localhost", "::1")

    def _post_ok(self) -> bool:
        if not self._host_ok() or self.headers.get("X-Aletheia") != "1":
            self._json(403, {"ok": False, "error": "forbidden"})
            return False
        origin = self.headers.get("Origin")
        if origin:
            parsed = urllib.parse.urlparse(origin)
            if parsed.hostname not in ("127.0.0.1", "localhost", "::1"):
                self._json(403, {"ok": False, "error": "bad origin"})
                return False
        return True

    def _body(self) -> dict:
        length = int(self.headers.get("Content-Length") or 0)
        if length <= 0 or length > 1_000_000:
            return {}
        try:
            return json.loads(self.rfile.read(length).decode("utf-8"))
        except (ValueError, UnicodeDecodeError):
            return {}

    # -- routing -----------------------------------------------------
    def do_GET(self):
        if not self._host_ok():
            self._json(403, {"ok": False, "error": "host not allowed"})
            return
        url = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(url.query)

        if url.path == "/api/cases":
            self._json(200, {"ok": True, "cases": case_list(self.cases_root)})
            return
        if url.path == "/api/case":
            name = (qs.get("case") or [""])[0]
            try:
                cdir = resolve_case(self.cases_root, name)
                data = build_report(cdir)
                data["name"] = name
                data["progress"] = read_progress(cdir)
                self._json(200, {"ok": True, "data": data})
            except (ValueError, SystemExit) as exc:
                self._json(404, {"ok": False, "error": str(exc)})
            return
        if url.path == "/api/progress":
            name = (qs.get("case") or [""])[0]
            try:
                cdir = resolve_case(self.cases_root, name)
                self._json(200, {"ok": True, "progress": read_progress(cdir)})
            except ValueError as exc:
                self._json(404, {"ok": False, "error": str(exc)})
            return
        if url.path == "/api/report":
            name = (qs.get("case") or [""])[0]
            fmt = (qs.get("format") or ["html"])[0]
            try:
                cdir = resolve_case(self.cases_root, name)
                data = build_report(cdir)
                if fmt == "json":
                    body = json.dumps(data, indent=2).encode("utf-8")
                    ctype = "application/json"
                else:
                    body = render_html(data).encode("utf-8")
                    ctype = "text/html; charset=utf-8"
                extra = {}
                if (qs.get("download") or ["0"])[0] == "1":
                    ext = "json" if fmt == "json" else "html"
                    fn = f"aletheia-{data['case']['case_id']}.{ext}"
                    extra["Content-Disposition"] = f'attachment; filename="{fn}"'
                self._send(200, body, ctype, extra)
            except (ValueError, SystemExit) as exc:
                self._json(404, {"ok": False, "error": str(exc)})
            return

        path = "/index.html" if url.path == "/" else url.path
        full = os.path.realpath(os.path.join(STATIC, path.lstrip("/")))
        if not full.startswith(os.path.realpath(STATIC) + os.sep):
            self._json(403, {"ok": False, "error": "forbidden"})
            return
        if not os.path.isfile(full):
            self._json(404, {"ok": False, "error": "not found"})
            return
        ctype = {
            ".html": "text/html; charset=utf-8",
            ".css": "text/css; charset=utf-8",
            ".js": "application/javascript; charset=utf-8",
            ".svg": "image/svg+xml",
        }.get(os.path.splitext(full)[1], "application/octet-stream")
        with open(full, "rb") as fh:
            self._send(200, fh.read(), ctype)

    def do_POST(self):
        if not self._post_ok():
            return
        if not self._host_ok():
            self._json(403, {"ok": False, "error": "host not allowed"})
            return
        url = urllib.parse.urlparse(self.path)
        body = self._body()
        binary = find_binary()

        try:
            if url.path == "/api/acquire":
                cdir = resolve_case(self.cases_root, str(body.get("case", "")))
                source = str(body.get("source", "")).strip()
                ev_id = str(body.get("id", "")).strip()
                label = str(body.get("label", "")).strip()
                algo = str(body.get("algo", "B")).upper()
                if not source or not ev_id:
                    self._json(400, {"ok": False, "error": "source and id are required"})
                    return
                args = [binary, "acquire", cdir, source, "--id", ev_id]
                if label:
                    args += ["--label", label]
                args += ["--algo", "A" if algo == "A" else "B"]
                if body.get("allow_unprotected"):
                    args.append("--allow-unprotected")
                self._json(200, run_cmd(args))
                return

            if url.path == "/api/verify":
                cdir = resolve_case(self.cases_root, str(body.get("case", "")))
                ev_id = str(body.get("id", "")).strip()
                algo = str(body.get("algo", "B")).upper()
                self._json(200, run_cmd(
                    [binary, "verify", cdir, ev_id, "--algo", "A" if algo == "A" else "B"]))
                return

            if url.path == "/api/check":
                cdir = resolve_case(self.cases_root, str(body.get("case", "")))
                self._json(200, run_cmd([binary, "custody-check", cdir], timeout=120))
                return

            if url.path == "/api/protect":
                device = str(body.get("device", "")).strip()
                action = str(body.get("action", "status")).strip()
                if not device or action not in ("on", "off", "status"):
                    self._json(400, {"ok": False, "error": "device and action are required"})
                    return
                args = [binary, "protect"]
                case_name = str(body.get("case", "")).strip()
                if case_name:
                    try:
                        args += ["--case", resolve_case(self.cases_root, case_name)]
                    except ValueError as exc:
                        self._json(404, {"ok": False, "error": str(exc)})
                        return
                args += [device, action]
                self._json(200, run_cmd(args, timeout=30))
                return

            if url.path == "/api/daemon":
                cdir = resolve_case(self.cases_root, str(body.get("case", "")))
                interval = int(body.get("interval", 30) or 30)
                proc = subprocess.Popen(
                    [binary, "daemon", cdir, "--interval", str(interval)],
                    cwd=ROOT,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    start_new_session=True,
                )
                self._json(200, {"ok": True, "pid": proc.pid})
                return
        except (ValueError, OSError) as exc:
            self._json(400, {"ok": False, "error": str(exc)})
            return

        self._json(404, {"ok": False, "error": "not found"})


def main() -> int:
    global CASES_ROOT
    ap = argparse.ArgumentParser(description="ALETHEIA OS local dashboard")
    ap.add_argument("--cases-root", default=CASES_ROOT)
    ap.add_argument("--port", type=int, default=8484)
    args = ap.parse_args()

    CASES_ROOT = os.path.abspath(os.path.expanduser(args.cases_root))
    os.makedirs(CASES_ROOT, exist_ok=True)
    Handler.cases_root = CASES_ROOT

    # The dashboard has no authentication; do not expose it on the network.
    httpd = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    httpd.daemon_threads = True
    print(f"ALETHEIA OS workstation on http://127.0.0.1:{args.port}  (cases: {CASES_ROOT})")
    print(f"binary: {find_binary()}")
    sys.stdout.flush()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
