"""A deliberately half-working stand-in for run.py.

Answers GET /health with 200 + a CARLA-shaped body (so the panel's "is the
backend up?" probe succeeds), and answers every other endpoint with 500 (so the
catalog can never load: /maps, /vehicles, /weather, /algorithms all fail).

Used to prove the panel's start gate does not lift on /health alone.
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _send(self, code, payload):
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        print(f"{self.command} {self.path} -> {code}", flush=True)

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/health":
            self._send(200, {"ok": True, "carla": {"connected": False, "host": "127.0.0.1", "port": 2000}})
        else:
            self._send(500, {"error": "synthetic: catalog endpoint intentionally broken"})

    def log_message(self, fmt, *args):  # keep the console output to our own lines
        pass


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
