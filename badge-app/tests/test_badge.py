"""Off-board tests for the Python side. Run: python3 -m unittest discover -s tests"""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python"))

from badge_core import NearbySnapshot, ProximityTracker, Settings, SettingsStore, clean_name  # noqa: E402
from controller import BLE_ERROR, BLE_OFF, BLE_OK, BadgeController  # noqa: E402


class CleanNameTest(unittest.TestCase):
    def test_folds_accents_and_limits(self):
        self.assertEqual(clean_name("  Dániel   Németh  "), "Daniel Nemeth")
        self.assertEqual(clean_name("x" * 40), "x" * 20)
        self.assertEqual(clean_name("a\tb\nc\x00"), "a b c")
        self.assertEqual(clean_name("🚀"), "")


class SettingsStoreTest(unittest.TestCase):
    def test_roundtrip_and_clamping(self):
        with tempfile.TemporaryDirectory() as d:
            store = SettingsStore(Path(d) / "sub" / "settings.json")
            self.assertEqual(store.load(), Settings())  # missing file -> defaults
            store.save(Settings("Ann", -200, 99, 500))
            self.assertEqual(store.load(), Settings("Ann", -100, 31, 64))

    def test_corrupt_file_gives_defaults(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "settings.json"
            p.write_text("{not json")
            self.assertEqual(SettingsStore(p).load(), Settings())


def dev(addr, rssi, name=None, age=0.5):
    return {"address": addr, "name": name or addr, "rssi": rssi, "age": age}


class ProximityTest(unittest.TestCase):
    def test_threshold_hysteresis_and_order(self):
        t = ProximityTracker(hysteresis_db=4)
        s = t.update([dev("a", -70), dev("b", -60), dev("c", -50)], -65, 0)
        self.assertEqual([n for n, _ in s.entries], ["c", "b"])
        self.assertEqual(s.strength, 15)
        # b drops to -67: still in range (hysteresis); a rises to -67: not yet
        s = t.update([dev("a", -67), dev("b", -67)], -65, 1)
        self.assertEqual([n for n, _ in s.entries], ["b"])
        s = t.update([dev("b", -70)], -65, 2)
        self.assertEqual(s.count, 0)

    def test_stale_reports_ignored(self):
        t = ProximityTracker(stale_s=20)
        self.assertEqual(t.update([dev("a", -40, age=30)], -65, 0).count, 0)

    def test_new_seq_only_for_new_badges(self):
        t = ProximityTracker(new_after_s=300)
        self.assertEqual(t.update([dev("a", -50)], -65, 0).new_seq, 1)
        self.assertEqual(t.update([dev("a", -50)], -65, 1).new_seq, 1)
        t.update([], -65, 2)
        self.assertEqual(t.update([dev("a", -50)], -65, 100).new_seq, 1)  # back soon
        t.update([], -65, 101)
        self.assertEqual(t.update([dev("a", -50)], -65, 500).new_seq, 2)  # long gone

    def test_encode_entries(self):
        s = NearbySnapshot(2, 5, 1, [("Ann\tX", -50), ("Bob", -60), ("C", -61), ("D", -62)])
        self.assertEqual(s.encode_entries(), "Ann X\t-50\nBob\t-60\nC\t-61")


class FakeBridge:
    def __init__(self):
        self.calls = []
        self.fail = False

    def call(self, method, *args, timeout=None):
        if self.fail:
            raise TimeoutError("no sketch")
        self.calls.append((method, args))
        return 1

    def last(self, method):
        return [a for m, a in self.calls if m == method][-1]


class FakeBle:
    def __init__(self):
        self.devices = []
        self.write = None
        self.error = None
        self.configured = []
        self.poweroffs = 0
        self.down = False

    def _status(self, enabled=True):
        if self.down:
            raise OSError("socket missing")
        return {"ok": True, "advertising": enabled, "scanning": enabled, "error": self.error,
                "devices": self.devices, "write": self.write}

    def status(self):
        return self._status(self.configured[-1][1] if self.configured else False)

    def configure(self, name, enabled, allow_write):
        self.configured.append((name, enabled, allow_write))
        return self._status(enabled)

    def poweroff(self):
        self.poweroffs += 1


class ControllerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.store = SettingsStore(Path(self.tmp.name) / "settings.json")
        self.store.save(Settings("Ann", -65, 14, 32))
        self.bridge, self.ble = FakeBridge(), FakeBle()
        self.now = 0.0
        self.c = BadgeController(self.bridge, self.ble, self.store, clock=lambda: self.now)

    def tearDown(self):
        self.tmp.cleanup()

    def step(self, dt=1.0):
        self.now += dt
        self.c.tick()

    def test_startup_pushes_settings_and_nearby(self):
        self.ble.devices = [dev("x", -50, "Bob")]
        self.step()
        self.assertEqual(self.bridge.last("badge_set_settings"), ("Ann", -65, 14, 32))
        self.assertEqual(self.ble.configured[-1], ("Ann", True, False))
        self.assertEqual(self.bridge.last("badge_set_nearby"), (BLE_OK, 1, 15, 1, "Bob\t-50"))

    def test_retries_settings_until_sketch_answers(self):
        self.bridge.fail = True
        self.step()
        self.assertFalse(self.c.mcu_synced)
        self.bridge.fail = False
        self.step()
        self.assertTrue(self.c.mcu_synced)

    def test_settings_from_badge_are_persisted_and_renamed_on_ble(self):
        self.step()
        self.c.on_settings("Zed", -70, 31, 10)
        self.step()
        self.assertEqual(self.store.load(), Settings("Zed", -70, 31, 10))
        self.assertEqual(self.ble.configured[-1], ("Zed", True, False))

    def test_sleep_wake_shutdown(self):
        self.step()
        self.c.on_power(0)
        self.step()
        self.assertEqual(self.ble.configured[-1][1], False)
        self.assertEqual(self.bridge.last("badge_set_nearby")[0], BLE_OFF)
        self.c.on_power(1)
        self.step()
        self.assertEqual(self.ble.configured[-1][1], True)
        self.c.on_power(2)
        self.step()
        self.assertEqual(self.ble.poweroffs, 1)

    def test_phone_write_only_when_enabled(self):
        self.step()
        self.ble.write = {"seq": 1, "name": "Prank"}
        self.step()
        self.assertEqual(self.c.settings.name, "Ann")  # not allowed
        self.c.on_phone_edit(1)
        self.step()
        self.assertEqual(self.ble.configured[-1], ("Ann", True, True))
        self.ble.write = {"seq": 2, "name": "Bea"}
        self.step()
        self.assertEqual(self.c.settings.name, "Bea")
        self.assertEqual(self.store.load().name, "Bea")
        self.assertEqual(self.bridge.last("badge_set_settings")[0], "Bea")
        self.assertFalse(self.c.allow_write)

    def test_old_write_not_replayed_on_start(self):
        self.ble.write = {"seq": 5, "name": "Old"}
        self.c.on_phone_edit(1)
        self.step()
        self.assertEqual(self.c.settings.name, "Ann")

    def test_ble_service_down(self):
        self.ble.down = True
        self.step()
        self.assertEqual(self.bridge.last("badge_set_nearby")[0], BLE_ERROR)
        self.ble.down = False
        self.step()
        self.assertEqual(self.bridge.last("badge_set_nearby")[0], BLE_OK)

    def test_hello_resends_settings(self):
        self.step()
        n = len([1 for m, _ in self.bridge.calls if m == "badge_set_settings"])
        self.c.on_hello(1)
        self.step()
        self.assertEqual(len([1 for m, _ in self.bridge.calls if m == "badge_set_settings"]), n + 1)


if __name__ == "__main__":
    unittest.main()
