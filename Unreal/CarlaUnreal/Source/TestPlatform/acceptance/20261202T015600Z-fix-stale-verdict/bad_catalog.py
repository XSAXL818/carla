"""A backend that is up and answers /health quickly, but never hands over the catalog.

This is the "gate is red for a reason that has nothing to do with the port" case:
the process is alive, the port is open, /health says ok -- only /maps (and
friends) answer 500. The panel's verdict must blame the catalog, and must never
say 「后端进程已退出」 just because the gate is red.
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765

HEALTH = json.dumps({
    "status": "ok",
    "tick_state": "idle",
    "carla": {"connected": True},
    "sessions": {"current": None},
}).encode()
FAIL = json.dumps({"error": "catalog unavailable"}).encode()


class BadCatalog(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _answer(self, body, code):
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        print(f"[bad-catalog] {self.command} {self.path} -> {code}", flush=True)

    def do_GET(self):
        if self.path.startswith("/health"):
            self._answer(HEALTH, 200)
        else:
            self._answer(FAIL, 500)

    def do_POST(self):
        self._answer(FAIL, 500)

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), BadCatalog)
    print(f"[bad-catalog] listening on 127.0.0.1:{PORT}: /health ok, catalog 500", flush=True)
    srv.serve_forever()
