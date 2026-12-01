import socket
import sys

sock = socket.socket()
sock.bind(("127.0.0.1", 8765))
sock.listen(64)
print("blocker listening on 127.0.0.1:8765 (accept then close)", flush=True)
while True:
    try:
        conn, _addr = sock.accept()
        conn.close()
    except Exception as exc:  # pragma: no cover
        print("accept error: %r" % (exc,), flush=True)
