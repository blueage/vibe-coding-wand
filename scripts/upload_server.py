#!/usr/bin/env python3
"""Local HTTP receiver for TR205 battery log uploads.

Endpoints:
  GET  /ping
  POST /upload/<filename>

Uploads are written to <repo>/measurements/uploads/<filename> (latest) and
archived under <repo>/measurements/uploads/history/.
"""
import argparse
import datetime
import http.server
import json
import os
import pathlib
import re
import subprocess
import urllib.parse
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "measurements" / "uploads"
HIST_DIR = OUT_DIR / "history"
LOCK = threading.Lock()
ALLOWED = {"battery_monitor.csv", "battery_summary.txt"}


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "TR205LogSink/1.0"

    def log_message(self, fmt, *args):
        line = "%s %s - %s" % (
            datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
            self.client_address[0],
            fmt % args,
        )
        print(line, flush=True)

    def _reply(self, code, body=b"", content_type="text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _serve_file(self, path, content_type):
        try:
            data = path.read_bytes()
        except OSError:
            self._reply(404, b"not found\n")
            return
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _ensure_report(self):
        report = ROOT / "measurements" / "battery_report.html"
        try:
            subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "make_battery_report.py")],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
            )
        except Exception:
            pass
        return report

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path.rstrip("/") == "/ping":
            self._reply(200, b"pong\n")
            return
        if path in ("/", "/index.html", "/battery_report.html"):
            report = self._ensure_report()
            self._serve_file(report, "text/html; charset=utf-8")
            return
        if path == "/api/status":
            csv_path = OUT_DIR / "battery_monitor.csv"
            sum_path = OUT_DIR / "battery_summary.txt"
            report_path = ROOT / "measurements" / "battery_report.html"
            def st(p):
                try:
                    stt = p.stat()
                    return {
                        "mtime": int(stt.st_mtime),
                        "mtime_ns": stt.st_mtime_ns,
                        "size": stt.st_size,
                    }
                except OSError:
                    return None
            body = json.dumps({
                "ok": True,
                "csv": st(csv_path),
                "summary": st(sum_path),
                "report": st(report_path),
                "now": int(time.time()),
            }).encode()
            self._reply(200, body, "application/json; charset=utf-8")
            return
        if path == "/battery_monitor.csv":
            self._serve_file(OUT_DIR / "battery_monitor.csv", "text/csv; charset=utf-8")
            return
        if path == "/battery_summary.txt":
            self._serve_file(OUT_DIR / "battery_summary.txt", "text/plain; charset=utf-8")
            return
        self._reply(404, b"not found\n")

    def do_POST(self):
        if not self.path.startswith("/upload/"):
            self._reply(404, b"not found\n")
            return
        name = self.path[len("/upload/"):].split("?", 1)[0]
        name = os.path.basename(name)
        if name not in ALLOWED:
            self._reply(400, b"bad filename\n")
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self._reply(400, b"bad length\n")
            return
        if length <= 0 or length > 16 * 1024 * 1024:
            self._reply(400, b"bad size\n")
            return
        data = self.rfile.read(length)
        if len(data) != length:
            self._reply(400, b"short body\n")
            return
        now = time.time()
        stamp = datetime.datetime.fromtimestamp(now).strftime("%Y%m%d_%H%M%S")
        with LOCK:
            OUT_DIR.mkdir(parents=True, exist_ok=True)
            HIST_DIR.mkdir(parents=True, exist_ok=True)
            latest = OUT_DIR / name
            tmp = OUT_DIR / (name + ".tmp")
            tmp.write_bytes(data)
            os.replace(tmp, latest)
            stem, ext = os.path.splitext(name)
            if name == "battery_monitor.csv":
                hist_name = f"{stem}_{stamp}{ext}"
                (HIST_DIR / hist_name).write_bytes(data)
                # Keep the newest 80 snapshots.
                snaps = sorted(HIST_DIR.glob(f"{stem}_*{ext}"))
                for old in snaps[:-80]:
                    try:
                        old.unlink()
                    except OSError:
                        pass
        self.log_message("stored %s (%d bytes)", name, len(data))
        # Regenerate the self-contained HTML snapshot report after each upload.
        try:
            subprocess.run(
                [sys.executable, str(ROOT / "scripts" / "make_battery_report.py")],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
            )
        except Exception:
            pass
        self._reply(200, b"ok\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=18080)
    args = ap.parse_args()
    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(HIST_DIR, exist_ok=True)
    srv = http.server.ThreadingHTTPServer((args.host, args.port), Handler)
    print(f"listening on {args.host}:{args.port}, out={OUT_DIR}", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()