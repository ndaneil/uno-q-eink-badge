# Internal interfaces

```
 STM32 sketch  <-- Bridge (RPC) -->  python/main.py  <-- Unix socket (JSON lines) -->  ble-badge service (Docker)
 e-ink UI, buttons, LEDs             settings file, proximity logic                   BlueZ: advertise, GATT, scan, poweroff
```

## Bridge: Python -> sketch (`Bridge.call`)

| Method | Arguments | Meaning |
|---|---|---|
| `badge_ping` | – | returns 1; used to check the sketch is up |
| `badge_set_settings` | `name: str, threshold: int, anim_mask: int, brightness: int` | persisted settings (sent at start, on `badge_hello` and after a BLE name write) |
| `badge_set_nearby` | `ble_status: int, count: int, strength: int, new_seq: int, entries: str` | proximity snapshot, sent on change and every 5 s |

* `ble_status`: 0 = off (badge asleep), 1 = running, 2 = BLE unavailable / error.
* `strength`: dB by which the strongest in-range badge exceeds the threshold (0..40).
* `new_seq`: increments whenever a badge enters range that was not in range in the last 5 minutes (comet trigger).
* `entries`: up to 3 lines `NAME\tRSSI`, strongest first, separated by `\n`.

## Bridge: sketch -> Python (`Bridge.notify`)

| Method | Arguments | Meaning |
|---|---|---|
| `badge_hello` | `1` | sketch booted and has no settings yet (repeated every 3 s until it gets them) |
| `badge_settings` | `name, threshold, anim_mask, brightness` | user changed something on the device: persist it |
| `badge_power` | `mode` | 0 = sleep (stop BLE), 1 = wake, 2 = shut down Linux |
| `badge_phone_edit` | `on` | 1 = accept one name write over BLE, 0 = stop accepting |

`anim_mask` bits: 1 idle rainbow, 2 idle breathe, 4 proximity pulse, 8 new-badge comet, 16 sparkle.

## BLE

* Service UUID `42d0a6e0-0001-4c1b-9f7e-d0e5a11c0042` (advertised, used as the scan filter for other badges).
* Name characteristic `42d0a6e0-0002-4c1b-9f7e-d0e5a11c0042`: read = UTF-8 badge name; write = new name, **only accepted while "Name from phone" is open on the badge**.
* The advertised local name is the badge name (it goes into the scan response when it does not fit the advertisement).

## Socket: Python <-> BLE service

One JSON object per line on `data/ble-badge/ble.sock`, one request per connection.

* `{"op": "status"}`
* `{"op": "configure", "name": "...", "enabled": true, "allow_write": false}`
* `{"op": "poweroff"}`

Every reply is a status object:
`{"ok", "enabled", "advertising", "scanning", "error", "name", "devices": [{"address", "name", "rssi", "age"}], "write": {"seq", "name"} | null}`
