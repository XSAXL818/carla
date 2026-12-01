"""Fake test-platform backend with selectable failure modes.

Modes:
  slow  <delay>  -- every request answered after <delay> seconds (200).
                    Models "process is there, answers too slowly".
  half           -- /health answered 200 immediately, every other path 500.
                    Models "started, but the catalog cannot be read".
  silent         -- accept the connection and never answer (models a stuck
                    backend that still owns the socket).

Usage: python fake_backend.py <slow|half|silent> [delay] [port]
Prints one line per request with a monotonic timestamp so the editor log can be
correlated with what the fake actually received.
"""
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MODE = sys.argv[1] if len(sys.argv) > 1 else "slow"
DELAY = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 8765

T0 = time.time()

HEALTH_BODY = json.dumps({
    "status": "ok",
    "tick_state": "idle",
    "carla": {"connected": True},
    "sessions": {"current": None},
}).encode()

OTHER_BODY = json.dumps({"detail": "catalog unavailable (fake)"}).encode()


def log(msg):
    print(f"[fake {MODE}] {time.time() - T0:8.3f}s {msg}", flush=True)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _reply(self, code, body):
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _handle(self):
        log(f"{self.command} {self.path}")
        if MODE == "slow":
            time.sleep(DELAY)
            self._reply(200, HEALTH_BODY if self.path.startswith("/health") else OTHER_BODY)
            log(f"answered {self.path} after {DELAY:.0f}s")
        elif MODE == "half":
            if self.path.startswith("/health"):
                self._reply(200, HEALTH_BODY)
            else:
                self._reply(500, OTHER_BODY)
        elif MODE == "silent":
            # Hold the socket open and never answer: the client's timeout is the
            # only way out. Keep the connection from being closed by the server.
            time.sleep(3600)
        else:
            self._reply(404, b"{}")

    do_GET = _handle
    do_POST = _handle

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    srv.daemon_threads = True
    print(f"[fake {MODE}] listening on 127.0.0.1:{PORT} delay={DELAY}", flush=True)
    srv.serve_forever()
