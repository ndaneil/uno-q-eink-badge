"""UNO Q e-ink board self-test - Linux side.

The sketch runs the actual hardware test. This side logs what the MCU reports
over the Bridge and prints a summary once every button has been seen.
"""
import logging
import time

from arduino.app_utils import App, Bridge

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
log = logging.getLogger("selftest")

BUTTONS = ["SW6 (D2)", "SW5 (D3)", "SW4 (D4)", "SW3 (D5)", "SW2 (D7)"]
seen: set[int] = set()
reported_all = False


def on_button_event(index: int, ref: str, pressed: bool):
    global reported_all
    name = BUTTONS[index] if 0 <= index < len(BUTTONS) else ref
    log.info("Button %s %s", name, "pressed" if pressed else "released")
    if pressed:
        seen.add(index)
        missing = [BUTTONS[i] for i in range(len(BUTTONS)) if i not in seen]
        if missing:
            log.info("Buttons still to test: %s", ", ".join(missing))
        elif not reported_all:
            reported_all = True
            log.info("All %d buttons OK", len(BUTTONS))


def on_selftest_step(part: str, status: str):
    log.info("[%s] %s", part, status)


Bridge.provide("button_event", on_button_event)
Bridge.provide("selftest_step", on_selftest_step)

started = False


def loop():
    global started, reported_all
    if not started:
        # The sketch already ran the LED test at boot, possibly before this
        # side was listening. Ask it to run again so the log shows every step.
        try:
            leds_ok = Bridge.call("leds_ok", timeout=5)
            log.info("MCU reachable; WS2812 driver %s", "ready" if leds_ok else "NOT ready")
            seen.clear()
            reported_all = False
            Bridge.call("run_selftest", timeout=5)
            log.info("Self-test started: watch the LEDs, then press every button")
            started = True
        except Exception as exc:  # MCU not up yet
            log.warning("Waiting for MCU: %s", exc)
            time.sleep(2)
            return
    time.sleep(1)


App.run(user_loop=loop)
