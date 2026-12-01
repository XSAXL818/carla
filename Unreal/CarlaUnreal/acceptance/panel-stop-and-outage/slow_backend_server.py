"""A backend that is alive but slow: it accepts connections and answers late.

Every request sleeps before answering, so the port stays open the whole time
while nothing comes back inside the panel's HTTP timeout. Used to prove the
panel does not read "slow" as "the process is gone": the listening socket is
there, so the gate must keep saying it is waiting for an answer instead of
naming an exit.
"""
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
DELAY = float(sys.argv[2]) if len(sys.argv) > 2 else 30.0


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _send(self, code, payload):
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        print(f"{self.command} {self.path} -> {code} after {DELAY:.0f} s", flush=True)

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        time.sleep(DELAY)
        if path == "/health":
            self._send(200, {"ok": True, "carla": {"connected": False, "host": "127.0.0.1", "port": 2000}})
        else:
            self._send(500, {"error": "synthetic: this backend answers late on purpose"})

    def do_POST(self):
        time.sleep(DELAY)
        self._send(500, {"error": "synthetic: this backend answers late on purpose"})

    def log_message(self, fmt, *args):
        pass


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
