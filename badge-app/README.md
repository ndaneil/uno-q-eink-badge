# Conference Badge (Arduino UNO Q + 4.2" e-ink)

An e-ink name badge that is also a BLE proximity gadget. It advertises itself with a custom BLE service and listens for other badges. When one comes closer than an RSSI threshold you set on the badge, the 12 RGB LEDs react and its name shows in a "Nearby" area on the display.

![All screens](docs/screens.png)

## Buttons

| Button | Key | Badge screen | Menus | Name editor |
|---|---|---|---|---|
| SW2 (D7) | UP | – | move up | next letter (hold to repeat) |
| SW4 (D4) | DOWN | – | move down | previous letter (hold to repeat) |
| SW6 (D2) | LEFT | – | back / cancel | cursor left; **hold** = cancel |
| SW5 (D3) | RIGHT | open menu | select | cursor right / add a slot |
| SW3 (D5) | OK | open menu | select / toggle / save | save |

While asleep (DON'T PANIC), **hold OK** (1.5 s) to wake. Menus go back to the badge after 60 s with no input.

## Menu

- **Edit name**: on-device picker with up to 20 characters (`A-Z a-z 0-9 . - _ ' ! & @ # +` and space). Trailing spaces are dropped.
- **Name from phone**: for 2 minutes the badge accepts **one** write of a new name to the BLE name characteristic, for example from nRF Connect. Writes at any other time are ignored, so nobody nearby can rename your badge.
- **RSSI threshold** (−100 … −30 dBm, default −65): badges at or above this signal count as "nearby". They stay nearby until they drop 4 dB below it (hysteresis).
- **LED brightness** (1 … 64, default 32): previewed live. The LED driver hard-limits every channel to 64.
- **LED animations**: each one can be turned on or off:
  - *Idle rainbow* / *Idle breathe*: when no badge is near; with both on you get a breathing rainbow.
  - *Proximity pulse*: green pulse that gets faster and deeper as the other badge gets closer. When off, a static green bar graph shows the signal strength instead.
  - *New badge comet*: three laps of a comet when a badge enters range that was not near in the last 5 minutes.
  - *Sparkle*: random white twinkles on top of everything.
- **Sleep**: shows DON'T PANIC, turns the LEDs off and stops BLE. Hold OK to wake.
- **Shut down**: asks for confirmation, shows DON'T PANIC ("safe to unplug"), then powers off Linux. Replug power to start again.

Settings are saved in `data/badge/settings.json` and survive restarts.

## E-ink refresh

- **Partial refresh** (~0.7 s, no flashing): menu navigation, editors, and updates to the Nearby area.
- **Full refresh** (~4.5 s): when the badge screen appears, for DON'T PANIC, and after every 30 partial refreshes to clear ghosting.
- The Nearby area redraws at most every 10 s when the list of badges changes, and every 30 s when only the signal bars change.
- The PCB does not connect the panel's BUSY pin, so both refresh types wait a fixed time (`FULL_MS` / `PARTIAL_MS` in `sketch/epd42.h`). If partial updates look garbled, raise `PARTIAL_MS`.

## Architecture

```
sketch/            STM32: e-ink UI, buttons, LED animations (no external libraries)
python/            App Lab Python: settings file, proximity logic, glue
bricks/ble_badge/  Docker service with the host's D-Bus socket: BlueZ advertising,
                   GATT name characteristic, scanning, power-off via logind
```

The UNO Q's Bluetooth radio is on the Linux side, and the standard App Lab Python container has no access to BlueZ. That is why BLE runs in its own brick service, which mounts `/run/dbus/system_bus_socket` and runs as root inside its container. Bridge methods, the BLE UUIDs and the socket protocol are documented in [PROTOCOL.md](PROTOCOL.md).

* Service UUID: `42d0a6e0-0001-4c1b-9f7e-d0e5a11c0042`
* Name characteristic (read / write): `42d0a6e0-0002-4c1b-9f7e-d0e5a11c0042`

## Tests

```bash
python3 -m unittest discover -s tests -v
```

These cover the settings file, name cleaning, proximity and hysteresis, and the controller with a fake Bridge and a fake BLE service. Nothing here runs on the board.

## Notes / known limits

- Starting BLE sets the Bluetooth adapter's alias (the Linux BT name) to the badge name, because the bless library does it.
- The advertisement carries the 128-bit service UUID. The badge name usually goes into the scan response, which needs active scanning (the default here).
- The 5×7 font has no real descenders, so `g p q y` sit on the baseline.
