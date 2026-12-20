"""Container healthcheck: the service answers a status request."""
import json
import os
import socket
import sys

path = os.environ.get("BADGE_SOCKET", "/data/ble.sock")
try:
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(3)
        s.connect(path)
        s.sendall(b'{"op": "status"}\n')
        reply = json.loads(s.makefile().readline())
    sys.exit(0 if reply.get("ok") else 1)
except Exception:
    sys.exit(1)
