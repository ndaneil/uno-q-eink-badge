"""Synchronous client for the ble-badge service (stdlib only)."""
import json
import socket
from pathlib import Path


class BleBadgeError(RuntimeError):
    pass


class BleBadgeClient:
    def __init__(self, socket_path=None, timeout=5):
        root = Path(__file__).resolve().parents[2]
        self.socket_path = str(socket_path or root / "data/ble-badge/ble.sock")
        self.timeout = timeout

    def _request(self, payload):
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                s.settimeout(self.timeout)
                s.connect(self.socket_path)
                s.sendall((json.dumps(payload) + "\n").encode())
                line = s.makefile().readline()
            reply = json.loads(line)
        except (OSError, ValueError) as exc:
            raise BleBadgeError(f"BLE service unavailable: {exc}") from exc
        if not reply.get("ok"):
            raise BleBadgeError(reply.get("error") or "BLE service error")
        return reply

    def status(self):
        return self._request({"op": "status"})

    def configure(self, name, enabled, allow_write):
        return self._request(
            {"op": "configure", "name": name, "enabled": enabled, "allow_write": allow_write})

    def poweroff(self):
        return self._request({"op": "poweroff"})
