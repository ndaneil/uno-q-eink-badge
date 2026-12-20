"""BLE badge service: advertise, serve the name characteristic, scan for
other badges, and power off the host on request.

Runs in its own container with the host's D-Bus system socket mounted, so it
can talk to BlueZ (the App Lab Python container cannot). The app talks to it
over a Unix socket with one JSON request / reply line per connection.
"""
import asyncio
import json
import logging
import os
import time
import unicodedata

from bleak import BleakScanner
from bless import BlessServer, GATTAttributePermissions, GATTCharacteristicProperties
from dbus_fast import BusType, Variant
from dbus_fast.aio import MessageBus

SERVICE_UUID = os.environ.get("BADGE_SERVICE_UUID", "42d0a6e0-0001-4c1b-9f7e-d0e5a11c0042")
NAME_CHAR_UUID = os.environ.get("BADGE_NAME_CHAR_UUID", "42d0a6e0-0002-4c1b-9f7e-d0e5a11c0042")
ADAPTER = os.environ.get("BADGE_ADAPTER", "hci0")
SOCKET_PATH = os.environ.get("BADGE_SOCKET", "/data/ble.sock")
NAME_MAX = 20
FORGET_AFTER_S = 120   # drop devices not heard from for this long
EMA_ALPHA = 0.35       # RSSI smoothing
RETRY_S = 10

log = logging.getLogger("ble-badge")


def clean_name(raw: str) -> str:
    """Printable ASCII only (the e-ink font), accents folded, max 20 chars."""
    text = unicodedata.normalize("NFKD", raw)
    text = " ".join(text.split())  # tabs/newlines -> spaces
    text = "".join(c for c in text if 0x20 <= ord(c) <= 0x7E)
    return " ".join(text.split())[:NAME_MAX]


class BadgeRadio:
    def __init__(self):
        self.name = "Badge"
        self.enabled = False
        self.allow_write = False
        self.server = None
        self.scanner = None
        self.devices = {}  # address -> {"name", "rssi", "seen"}
        self.write_seq = 0
        self.write_name = None
        self.error = None
        self.lock = asyncio.Lock()

    # ---------------------------------------------------------- status
    def status(self):
        now = time.monotonic()
        for addr in [a for a, d in self.devices.items() if now - d["seen"] > FORGET_AFTER_S]:
            del self.devices[addr]
        devices = [
            {"address": a, "name": d["name"], "rssi": round(d["rssi"]), "age": round(now - d["seen"], 1)}
            for a, d in self.devices.items()
        ]
        return {
            "ok": True,
            "enabled": self.enabled,
            "advertising": self.server is not None,
            "scanning": self.scanner is not None,
            "error": self.error,
            "name": self.name,
            "allow_write": self.allow_write,
            "devices": devices,
            "write": {"seq": self.write_seq, "name": self.write_name} if self.write_seq else None,
        }

    # ---------------------------------------------------------- control
    async def configure(self, name=None, enabled=None, allow_write=None):
        async with self.lock:
            if allow_write is not None:
                self.allow_write = bool(allow_write)
            restart_adv = False
            if name is not None:
                name = clean_name(str(name)) or "Badge"
                if name != self.name:
                    self.name = name
                    restart_adv = True
            if enabled is not None and bool(enabled) != self.enabled:
                self.enabled = bool(enabled)
                restart_adv = True
            if restart_adv or (self.enabled and (self.server is None or self.scanner is None)):
                await self._apply()

    async def _apply(self):
        await self._stop_all()
        if not self.enabled:
            self.error = None
            return
        try:
            await power_on_adapter()
            await self._start_server()
            await self._start_scanner()
            self.error = None
            log.info("Advertising as %r and scanning", self.name)
        except Exception as exc:  # BlueZ missing, adapter blocked, ...
            self.error = f"{type(exc).__name__}: {exc}"
            log.warning("BLE start failed: %s", self.error)
            await self._stop_all()

    async def retry_loop(self):
        while True:
            await asyncio.sleep(RETRY_S)
            if self.enabled and (self.server is None or self.scanner is None):
                async with self.lock:
                    await self._apply()

    # ---------------------------------------------------------- GATT server
    async def _start_server(self):
        server = BlessServer(name=self.name, loop=asyncio.get_running_loop(), adapter=ADAPTER)
        server.read_request_func = self._on_read
        server.write_request_func = self._on_write
        await server.add_new_service(SERVICE_UUID)
        await server.add_new_characteristic(
            SERVICE_UUID,
            NAME_CHAR_UUID,
            GATTCharacteristicProperties.read | GATTCharacteristicProperties.write,
            bytearray(self.name.encode()),
            GATTAttributePermissions.readable | GATTAttributePermissions.writeable,
        )
        await server.start()
        self.server = server

    def _on_read(self, characteristic, **_kwargs):
        return bytearray(self.name.encode())

    def _on_write(self, characteristic, value, **_kwargs):
        try:
            text = bytes(value).decode("utf-8", errors="replace")
        except Exception:
            return
        name = clean_name(text)
        if not self.allow_write:
            log.info("Ignored BLE name write %r (not enabled on the badge)", name)
            return
        if name:
            self.write_seq += 1
            self.write_name = name
            log.info("BLE name write #%d: %r", self.write_seq, name)

    # ---------------------------------------------------------- scanner
    async def _start_scanner(self):
        scanner = BleakScanner(
            detection_callback=self._on_advertisement,
            service_uuids=[SERVICE_UUID],
            scanning_mode="active",
            adapter=ADAPTER,
        )
        await scanner.start()
        self.scanner = scanner

    def _on_advertisement(self, device, adv):
        if SERVICE_UUID not in [u.lower() for u in (adv.service_uuids or [])]:
            return
        addr = device.address
        name = clean_name(adv.local_name or device.name or "") or f"Badge {addr[-5:].replace(':', '')}"
        entry = self.devices.get(addr)
        if entry is None:
            self.devices[addr] = {"name": name, "rssi": float(adv.rssi), "seen": time.monotonic()}
        else:
            entry["rssi"] = EMA_ALPHA * adv.rssi + (1 - EMA_ALPHA) * entry["rssi"]
            entry["name"] = name
            entry["seen"] = time.monotonic()

    async def _stop_all(self):
        if self.scanner is not None:
            try:
                await self.scanner.stop()
            except Exception as exc:
                log.debug("scanner stop: %s", exc)
            self.scanner = None
        if self.server is not None:
            try:
                await self.server.stop()
                self.server.bus.disconnect()
            except Exception as exc:
                log.debug("server stop: %s", exc)
            self.server = None
        self.devices.clear()


async def system_bus():
    return await MessageBus(bus_type=BusType.SYSTEM).connect()


async def power_on_adapter():
    bus = await system_bus()
    try:
        path = f"/org/bluez/{ADAPTER}"
        intro = await bus.introspect("org.bluez", path)
        props = bus.get_proxy_object("org.bluez", path, intro).get_interface(
            "org.freedesktop.DBus.Properties")
        powered = await props.call_get("org.bluez.Adapter1", "Powered")
        if not powered.value:
            log.info("Powering on %s", ADAPTER)
            await props.call_set("org.bluez.Adapter1", "Powered", Variant("b", True))
    finally:
        bus.disconnect()


async def power_off_host():
    await asyncio.sleep(1)
    log.warning("Powering off the host (requested from the badge)")
    bus = await system_bus()
    path = "/org/freedesktop/login1"
    intro = await bus.introspect("org.freedesktop.login1", path)
    manager = bus.get_proxy_object("org.freedesktop.login1", path, intro).get_interface(
        "org.freedesktop.login1.Manager")
    await manager.call_power_off(False)


async def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    radio = BadgeRadio()
    background = set()

    async def handle(reader, writer):
        try:
            line = await asyncio.wait_for(reader.readline(), timeout=5)
            req = json.loads(line or b"{}")
            op = req.get("op", "status")
            if op == "configure":
                await radio.configure(req.get("name"), req.get("enabled"), req.get("allow_write"))
                reply = radio.status()
            elif op == "poweroff":
                await radio.configure(enabled=False)
                task = asyncio.create_task(power_off_host())
                background.add(task)
                task.add_done_callback(background.discard)
                reply = radio.status()
            else:
                reply = radio.status()
        except Exception as exc:
            reply = {"ok": False, "error": f"{type(exc).__name__}: {exc}"}
        writer.write((json.dumps(reply) + "\n").encode())
        try:
            await writer.drain()
        finally:
            writer.close()

    if os.path.exists(SOCKET_PATH):
        os.unlink(SOCKET_PATH)
    server = await asyncio.start_unix_server(handle, path=SOCKET_PATH)
    os.chmod(SOCKET_PATH, 0o666)  # the app container runs as another user
    log.info("Listening on %s", SOCKET_PATH)
    retry = asyncio.create_task(radio.retry_loop())
    async with server:
        await server.serve_forever()
    retry.cancel()


if __name__ == "__main__":
    asyncio.run(main())
