"""Pure badge logic: settings persistence and proximity tracking.

No Arduino or BLE imports, so it can be unit tested on any machine.
"""
from __future__ import annotations

import json
import os
import tempfile
import unicodedata
from dataclasses import asdict, dataclass, field
from pathlib import Path

NAME_MAX = 20
THRESHOLD_MIN, THRESHOLD_MAX = -100, -30
ANIM_RAINBOW, ANIM_BREATHE, ANIM_PULSE, ANIM_COMET, ANIM_SPARKLE = 1, 2, 4, 8, 16
ANIM_ALL = 31


def clean_name(raw: str) -> str:
    """Printable ASCII (what the e-ink font can draw), accents folded,
    whitespace collapsed, at most NAME_MAX characters."""
    text = unicodedata.normalize("NFKD", str(raw))
    text = " ".join(text.split())  # tabs/newlines -> spaces
    text = "".join(c for c in text if 0x20 <= ord(c) <= 0x7E)
    return " ".join(text.split())[:NAME_MAX]


def _clamp(value, lo, hi, default):
    try:
        return max(lo, min(hi, int(value)))
    except (TypeError, ValueError):
        return default


@dataclass
class Settings:
    name: str = "Your Name"
    threshold: int = -65
    anim_mask: int = ANIM_BREATHE | ANIM_PULSE | ANIM_COMET
    brightness: int = 32

    def normalized(self) -> "Settings":
        d = Settings()
        return Settings(
            name=clean_name(self.name) or d.name,
            threshold=_clamp(self.threshold, THRESHOLD_MIN, THRESHOLD_MAX, d.threshold),
            anim_mask=_clamp(self.anim_mask, 0, ANIM_ALL, d.anim_mask),
            brightness=_clamp(self.brightness, 1, 64, d.brightness),
        )


class SettingsStore:
    """JSON file, written atomically so a power cut never leaves half a file."""

    def __init__(self, path: Path):
        self.path = Path(path)

    def load(self) -> Settings:
        try:
            data = json.loads(self.path.read_text())
            known = {k: data[k] for k in asdict(Settings()) if k in data}
            return Settings(**known).normalized()
        except (OSError, ValueError, TypeError):
            return Settings()

    def save(self, settings: Settings) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=self.path.parent, prefix=".settings-")
        try:
            with os.fdopen(fd, "w") as f:
                json.dump(asdict(settings.normalized()), f, indent=2)
                f.flush()
                os.fsync(f.fileno())
            os.replace(tmp, self.path)
        except BaseException:
            try:
                os.unlink(tmp)
            except OSError:
                pass
            raise


@dataclass
class NearbySnapshot:
    count: int = 0
    strength: int = 0          # dB above threshold of the strongest badge
    new_seq: int = 0
    entries: list = field(default_factory=list)  # [(name, rssi)], strongest first

    def encode_entries(self, limit: int = 3) -> str:
        return "\n".join(f"{clean_name(n) or '?'}\t{int(r)}" for n, r in self.entries[:limit])

    def key(self):
        return (self.count, self.strength, self.new_seq, tuple(self.entries[:3]))


class ProximityTracker:
    """Decides which badges are "in range".

    * enter range at RSSI >= threshold,
    * stay in range until RSSI < threshold - hysteresis_db,
    * ignore reports older than stale_s,
    * a badge counts as *new* (comet) if it was not in range during the
      last new_after_s seconds.
    """

    def __init__(self, hysteresis_db: int = 4, stale_s: float = 20.0, new_after_s: float = 300.0):
        self.hysteresis_db = hysteresis_db
        self.stale_s = stale_s
        self.new_after_s = new_after_s
        self.in_range: set[str] = set()
        self.last_in_range: dict[str, float] = {}
        self.new_seq = 0

    def reset(self) -> None:
        self.in_range.clear()

    def update(self, devices: list[dict], threshold: int, now: float) -> NearbySnapshot:
        current = []
        for d in devices:
            if d.get("age", 0) > self.stale_s:
                continue
            addr, rssi = d["address"], int(d["rssi"])
            limit = threshold - self.hysteresis_db if addr in self.in_range else threshold
            if rssi >= limit:
                current.append(d)

        for d in current:
            addr = d["address"]
            if addr not in self.in_range:
                last = self.last_in_range.get(addr)
                if last is None or now - last > self.new_after_s:
                    self.new_seq += 1
        self.in_range = {d["address"] for d in current}
        for addr in self.in_range:
            self.last_in_range[addr] = now
        # Forget very old entries so the dict does not grow forever.
        for addr in [a for a, t in self.last_in_range.items() if now - t > 4 * self.new_after_s]:
            del self.last_in_range[addr]

        current.sort(key=lambda d: d["rssi"], reverse=True)
        strength = max(0, min(40, int(current[0]["rssi"]) - threshold)) if current else 0
        return NearbySnapshot(
            count=len(current),
            strength=strength,
            new_seq=self.new_seq,
            entries=[(d["name"], int(d["rssi"])) for d in current],
        )
