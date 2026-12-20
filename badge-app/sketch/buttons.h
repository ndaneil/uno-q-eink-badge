// Five-way navigation buttons (active low, internal pull-ups).
//
//   SW6 = D2 = LEFT    SW2 = D7 = UP     SW4 = D4 = DOWN
//   SW5 = D3 = RIGHT   SW3 = D5 = OK
//
// Events:
//   UP / DOWN    : PRESS on press, then auto-repeat while held.
//   LEFT/RIGHT/OK: PRESS on release (short press), or LONG once when held
//                  for LONG_MS (no PRESS is sent after a LONG).
#pragma once
#include <Arduino.h>

enum Key : uint8_t { KEY_LEFT, KEY_UP, KEY_DOWN, KEY_RIGHT, KEY_OK, KEY_COUNT };
enum KeyEventType : uint8_t { EV_PRESS, EV_LONG };

struct KeyEvent {
  Key key;
  KeyEventType type;
};

class Buttons {
 public:
  static constexpr uint32_t DEBOUNCE_MS = 25;
  static constexpr uint32_t LONG_MS = 1500;
  static constexpr uint32_t REPEAT_DELAY_MS = 450;
  static constexpr uint32_t REPEAT_MS = 120;

  void begin() {
    for (int i = 0; i < KEY_COUNT; i++) {
      pinMode(PINS[i], INPUT_PULLUP);
      st_[i] = {};
    }
  }

  // Call often from loop(). Returns true and fills `ev` when an event is ready.
  bool poll(KeyEvent& ev) {
    const uint32_t now = millis();
    for (int i = 0; i < KEY_COUNT; i++) {
      State& s = st_[i];
      const bool raw = digitalRead(PINS[i]) == LOW;
      if (raw != s.raw) {
        s.raw = raw;
        s.changedAt = now;
      }
      const bool repeat = (i == KEY_UP || i == KEY_DOWN);
      if (raw != s.down && now - s.changedAt >= DEBOUNCE_MS) {
        s.down = raw;
        if (raw) {
          s.pressedAt = now;
          s.longSent = false;
          s.nextRepeat = now + REPEAT_DELAY_MS;
          if (repeat) return emit(ev, (Key)i, EV_PRESS);
        } else if (!repeat && !s.longSent) {
          return emit(ev, (Key)i, EV_PRESS);
        }
      }
      if (s.down) {
        if (repeat && (int32_t)(now - s.nextRepeat) >= 0) {
          s.nextRepeat = now + REPEAT_MS;
          return emit(ev, (Key)i, EV_PRESS);
        }
        if (!repeat && !s.longSent && now - s.pressedAt >= LONG_MS) {
          s.longSent = true;
          return emit(ev, (Key)i, EV_LONG);
        }
      }
    }
    return false;
  }

  bool anyDown() const {
    for (int i = 0; i < KEY_COUNT; i++) if (st_[i].down) return true;
    return false;
  }

 private:
  struct State {
    bool raw, down, longSent;
    uint32_t changedAt, pressedAt, nextRepeat;
  };

  static bool emit(KeyEvent& ev, Key k, KeyEventType t) {
    ev.key = k;
    ev.type = t;
    return true;
  }

  static constexpr uint8_t PINS[KEY_COUNT] = {2, 7, 4, 3, 5};
  State st_[KEY_COUNT];
};
