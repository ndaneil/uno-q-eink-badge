// UI types used in function signatures. They live in a header because the
// Arduino builder inserts auto-generated prototypes near the top of the .ino,
// before any type defined in the .ino itself.
#pragma once
#include <stdint.h>

enum Screen : uint8_t {
  SCR_BOOT, SCR_BADGE, SCR_MENU, SCR_ANIM, SCR_NAME, SCR_VALUE, SCR_PHONE,
  SCR_CONFIRM_OFF, SCR_SLEEP, SCR_HALTED
};

enum ValueKind : uint8_t { VAL_THRESHOLD, VAL_BRIGHTNESS };
