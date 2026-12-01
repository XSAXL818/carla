"""A deliberately slow backend on :8765.

Every request is answered, but only after DELAY seconds. This is the third case
the panel has to tell apart from an outage: the process is there, the port is
open, it is just too slow to answer (CARLA stuck, disk thrashing, a paused
debugger on the backend). The panel must keep saying "正在启动后端…" and must
never conclude "后端进程已退出".
"""
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DELAY = float(sys.argv[1]) if len(sys.argv) > 1 else 30.0
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8765

BODY = json.dumps({
    "status": "ok",
    "tick_state": "idle",
    "carla": {"connected": True},
    "sessions": {"current": None},
}).encode()


class Slow(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _slow(self):
        started = time.time()
        print(f"[slow-backend] {self.command} {self.path} -> sleeping {DELAY}s", flush=True)
        time.sleep(DELAY)
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(BODY)))
        self.end_headers()
        self.wfile.write(BODY)
        print(f"[slow-backend] {self.command} {self.path} answered after {time.time() - started:.1f}s",
              flush=True)

    do_GET = _slow
    do_POST = _slow

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), Slow)
    print(f"[slow-backend] listening on 127.0.0.1:{PORT}, delay {DELAY}s", flush=True)
    srv.serve_forever()
