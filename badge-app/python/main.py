"""UNO Q conference badge - Linux side (App Lab entry point).

Persists the badge settings, relays between the sketch (e-ink UI, buttons,
LEDs) and the ble-badge brick service (BLE advertising, GATT, scanning).
"""
import logging
import sys
import time
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(APP_ROOT))

from arduino.app_utils import App, Bridge  # noqa: E402
from bricks.ble_badge import BleBadgeClient  # noqa: E402
from badge_core import SettingsStore  # noqa: E402
from controller import BadgeController  # noqa: E402

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s")

store = SettingsStore(APP_ROOT / "data" / "badge" / "settings.json")
controller = BadgeController(Bridge, BleBadgeClient(), store)
controller.register(Bridge)
logging.getLogger("badge").info("Loaded settings: %s", controller.settings)


def loop():
    controller.tick()
    time.sleep(0.2)


App.run(user_loop=loop)
