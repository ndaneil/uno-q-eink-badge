"""Glue between the sketch (Bridge) and the BLE service.

`bridge` needs `.call(method, *args, timeout=...)`, `ble` is a
BleBadgeClient-like object. Both are injected so this can be tested off the
board. Bridge callbacks may run on another thread: they only queue events,
and tick() (App loop thread) does the work.
"""
from __future__ import annotations

import logging
import queue
import time

from badge_core import NearbySnapshot, ProximityTracker, Settings, SettingsStore, clean_name

log = logging.getLogger("badge")

BLE_OFF, BLE_OK, BLE_ERROR = 0, 1, 2
POWER_SLEEP, POWER_WAKE, POWER_SHUTDOWN = 0, 1, 2


class BadgeController:
    POLL_S = 1.0
    RECONFIGURE_S = 10.0
    NEARBY_KEEPALIVE_S = 5.0
    PHONE_EDIT_MAX_S = 130.0

    def __init__(self, bridge, ble, store: SettingsStore, clock=time.monotonic):
        self.bridge = bridge
        self.ble = ble
        self.store = store
        self.clock = clock
        self.settings: Settings = store.load()
        self.events: queue.Queue = queue.Queue()
        self.tracker = ProximityTracker()

        self.mcu_synced = False
        self.awake = True
        self.allow_write = False
        self.phone_since = 0.0
        self.last_write_seq = None
        self.ble_status = BLE_ERROR
        self.ble_error_logged = None
        self.snapshot = NearbySnapshot()
        self.last_poll = -1e9
        self.last_configured = None
        self.last_configure_at = -1e9
        self.last_sent_key = None
        self.last_sent_at = -1e9

    # ------------------------------------------------ Bridge callbacks
    def register(self, bridge_module) -> None:
        bridge_module.provide("badge_hello", self.on_hello)
        bridge_module.provide("badge_settings", self.on_settings)
        bridge_module.provide("badge_power", self.on_power)
        bridge_module.provide("badge_phone_edit", self.on_phone_edit)

    def on_hello(self, *_args):
        self.events.put(("hello",))

    def on_settings(self, name, threshold, anim_mask, brightness):
        self.events.put(("settings", name, threshold, anim_mask, brightness))

    def on_power(self, mode):
        self.events.put(("power", int(mode)))

    def on_phone_edit(self, on):
        self.events.put(("phone_edit", bool(on)))

    # ------------------------------------------------ main step
    def tick(self) -> None:
        now = self.clock()
        while True:
            try:
                self._handle(self.events.get_nowait(), now)
            except queue.Empty:
                break

        if self.allow_write and now - self.phone_since > self.PHONE_EDIT_MAX_S:
            log.info("Phone name edit timed out")
            self.allow_write = False

        if not self.mcu_synced:
            self._push_settings()

        if now - self.last_poll >= self.POLL_S:
            self.last_poll = now
            self._poll_ble(now)
            self._push_nearby(now)

    # ------------------------------------------------ events
    def _handle(self, event, now):
        kind = event[0]
        if kind == "hello":
            log.info("Sketch started; sending settings")
            self.mcu_synced = False
            self.awake = True
            self.last_sent_key = None
        elif kind == "settings":
            _, name, threshold, anim_mask, brightness = event
            new = Settings(name, threshold, anim_mask, brightness).normalized()
            if new != self.settings:
                log.info("Settings changed on the badge: %s", new)
                self.settings = new
                self._save()
        elif kind == "power":
            mode = event[1]
            if mode == POWER_SLEEP:
                log.info("Badge going to sleep: BLE off")
                self.awake = False
                self.allow_write = False
            elif mode == POWER_WAKE:
                log.info("Badge woke up: BLE on")
                self.awake = True
            elif mode == POWER_SHUTDOWN:
                log.warning("Shutdown requested from the badge")
                self.awake = False
                self.allow_write = False
                try:
                    self.ble.poweroff()
                except Exception as exc:
                    log.error("Could not power off: %s", exc)
            self.last_poll = -1e9  # apply right away
        elif kind == "phone_edit":
            self.allow_write = event[1] and self.awake
            self.phone_since = now
            log.info("Phone name edit %s", "enabled" if self.allow_write else "disabled")
            self.last_poll = -1e9

    def _save(self):
        try:
            self.store.save(self.settings)
        except OSError as exc:
            log.error("Could not save settings: %s", exc)

    # ------------------------------------------------ sketch
    def _push_settings(self):
        s = self.settings
        try:
            self.bridge.call("badge_set_settings", s.name, s.threshold, s.anim_mask, s.brightness,
                             timeout=3)
            self.mcu_synced = True
            log.info("Settings sent to the sketch: %s", s)
        except Exception as exc:
            log.debug("Sketch not ready: %s", exc)

    def _push_nearby(self, now):
        snap = self.snapshot
        key = (self.ble_status, snap.key())
        if key == self.last_sent_key and now - self.last_sent_at < self.NEARBY_KEEPALIVE_S:
            return
        try:
            self.bridge.call("badge_set_nearby", self.ble_status, snap.count, snap.strength,
                             snap.new_seq, snap.encode_entries(), timeout=3)
            self.last_sent_key = key
            self.last_sent_at = now
        except Exception as exc:
            log.debug("Could not send nearby list: %s", exc)

    # ------------------------------------------------ BLE service
    def _poll_ble(self, now):
        desired = (self.settings.name, self.awake, self.allow_write)
        try:
            if desired != self.last_configured or now - self.last_configure_at >= self.RECONFIGURE_S:
                status = self.ble.configure(*desired)
                self.last_configured = desired
                self.last_configure_at = now
            else:
                status = self.ble.status()
        except Exception as exc:
            self._ble_down(str(exc))
            return

        self._check_written_name(status.get("write"))

        if not self.awake:
            self.ble_status = BLE_OFF
        elif status.get("error") or not (status.get("advertising") and status.get("scanning")):
            self._ble_down(status.get("error") or "starting")
            return
        else:
            if self.ble_error_logged:
                log.info("BLE running")
            self.ble_error_logged = None
            self.ble_status = BLE_OK

        if self.ble_status == BLE_OK:
            self.snapshot = self.tracker.update(status.get("devices", []), self.settings.threshold, now)
        else:
            self.tracker.reset()
            self.snapshot = NearbySnapshot(new_seq=self.tracker.new_seq)

    def _ble_down(self, reason):
        if reason != self.ble_error_logged:
            log.warning("BLE unavailable: %s", reason)
            self.ble_error_logged = reason
        self.ble_status = BLE_OFF if not self.awake else BLE_ERROR
        self.last_configured = None  # reconfigure when it comes back
        self.tracker.reset()
        self.snapshot = NearbySnapshot(new_seq=self.tracker.new_seq)

    def _check_written_name(self, write):
        seq = write["seq"] if write else 0
        if self.last_write_seq is None or seq < self.last_write_seq:
            self.last_write_seq = seq  # first poll or service restarted: no replay
            return
        if seq == self.last_write_seq:
            return
        self.last_write_seq = seq
        name = clean_name(write.get("name", ""))
        if not (self.allow_write and name):
            return
        log.info("Name set from phone: %r", name)
        self.settings.name = name
        self.settings = self.settings.normalized()
        self._save()
        self.allow_write = False
        self.mcu_synced = False
        self._push_settings()
