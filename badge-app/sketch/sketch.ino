// UNO Q conference badge + BLE proximity gadget (MCU side).
//
// This sketch owns the user interface: the 4.2" e-ink display, the five
// buttons and the 12 WS2812B LEDs. The Linux side (python/main.py and the
// ble-badge brick) persists the settings, advertises over BLE, scans for
// other badges and pushes the result here. See PROTOCOL.md.
//
// Buttons: SW6 LEFT (D2), SW2 UP (D7), SW4 DOWN (D4), SW5 RIGHT (D3), SW3 OK (D5)
// LEDs: D6 (PB1).  E-ink: RES D8, D/C D9, CS D10, SCL D13, SDA D11.

#include <Arduino_RouterBridge.h>
#include <atomic>
#include "epd42.h"
#include "ws2812.h"
#include "ledfx.h"
#include "buttons.h"
#include "ui_types.h"

// ===================================================================== HW
EPD42 epd(8, 9, 10);
WS2812 strip(6, 1, 12);
LedFx fx(strip);
Buttons buttons;

// ===================================================================== data
static const int BADGE_NAME_MAX = 20;
static const int THRESH_MIN = -100, THRESH_MAX = -30;
static const char CHARSET[] =
    " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_'!&@#+";

struct Settings {
  char name[BADGE_NAME_MAX + 1];
  int threshold;
  uint8_t anim;
  uint8_t bright;
};

struct Nearby {
  int ble;       // 0 off, 1 running, 2 error
  int count;     // badges in range
  int strength;  // dB above threshold of the strongest
  int newSeq;
  int n;         // entries listed
  char names[3][BADGE_NAME_MAX + 1];
  int rssi[3];
};

Settings cfg = {"Your Name", -65, ANIM_BREATHE | ANIM_PULSE | ANIM_COMET, 32};
bool cfgLoaded = false;
Nearby nb = {2, 0, 0, 0, 0, {{0}}, {0}};
int lastNewSeq = -1;

// ------------------------------------------------ Bridge thread -> loop()
// Bridge callbacks run on another thread. They write into these mailboxes
// using a sequence counter; loop() copies them out and retries on a torn
// read. The writer never waits, so there is no lock to deadlock on.
template <typename T>
struct Mailbox {
  std::atomic<uint32_t> seq{0};
  T value;
  uint32_t taken = 0;

  void put(const T& v) {  // single writer (Bridge thread)
    seq.fetch_add(1);     // odd: write in progress
    value = v;
    seq.fetch_add(1);     // even: done
  }

  bool take(T& out) {  // single reader (loop)
    for (;;) {
      uint32_t s1 = seq.load();
      if (s1 == taken) return false;
      if (s1 & 1) { delay(1); continue; }
      out = value;
      if (seq.load() == s1) { taken = s1; return true; }
    }
  }
};

Mailbox<Settings> inSettings;
Mailbox<Nearby> inNearby;

void copyName(char* dst, const String& src) {
  int n = 0;
  for (unsigned i = 0; i < src.length() && n < BADGE_NAME_MAX; i++) {
    char c = src[i];
    dst[n++] = (c >= 0x20 && c <= 0x7E) ? c : '?';
  }
  dst[n] = 0;
}

int rpcPing() { return 1; }

void rpcSetSettings(String name, int threshold, int anim, int bright) {
  Settings s;
  copyName(s.name, name);
  s.threshold = constrain(threshold, THRESH_MIN, THRESH_MAX);
  s.anim = anim & 0x1F;
  s.bright = constrain(bright, 1, 64);
  inSettings.put(s);
}

void rpcSetNearby(int ble, int count, int strength, int newSeq, String entries) {
  Nearby v = {};
  v.ble = ble;
  v.count = count < 0 ? 0 : count;
  v.strength = constrain(strength, 0, 40);
  v.newSeq = newSeq;
  int start = 0;
  while (v.n < 3 && start < (int)entries.length()) {
    int end = entries.indexOf('\n', start);
    if (end < 0) end = entries.length();
    String line = entries.substring(start, end);
    int tab = line.indexOf('\t');
    if (tab > 0) {
      copyName(v.names[v.n], line.substring(0, tab));
      v.rssi[v.n] = line.substring(tab + 1).toInt();
      v.n++;
    }
    start = end + 1;
  }
  inNearby.put(v);
}

void notifySettings() {
  Bridge.notify("badge_settings", String(cfg.name), cfg.threshold, (int)cfg.anim,
                (int)cfg.bright);
}

// ===================================================================== UI state
// Screen and ValueKind are in ui_types.h (see the note there).

Screen screen = SCR_BOOT;
int menuIdx = 0, animIdx = 0;
ValueKind valueKind = VAL_THRESHOLD;
int valueWork = 0, valueOrig = 0;
char nameWork[BADGE_NAME_MAX + 1];
int nameLen = 0, cursor = 0;

bool renderPending = false, renderFull = false;
int pendingPower = -1;  // badge_power to send once the screen is drawn
uint32_t lastKeyAt = 0, bootAt = 0, lastHelloAt = 0, phoneSince = 0;
uint32_t lastNearbyRender = 0;
String shownNamesSig, shownBarsSig;

static const uint32_t MENU_TIMEOUT_MS = 60000;
static const uint32_t PHONE_TIMEOUT_MS = 120000;
static const uint32_t NEARBY_LIST_MIN_MS = 10000;  // list change -> redraw
static const uint32_t NEARBY_BARS_MIN_MS = 30000;  // only bars changed

const char* const MENU_ITEMS[] = {
  "Edit name", "Name from phone", "RSSI threshold", "LED brightness",
  "LED animations", "Sleep", "Shut down", "Back to badge"
};
const int MENU_COUNT = sizeof(MENU_ITEMS) / sizeof(MENU_ITEMS[0]);

const char* const ANIM_ITEMS[] = {
  "Idle rainbow", "Idle breathe", "Proximity pulse", "New badge comet", "Sparkle", "Back"
};
const int ANIM_COUNT = sizeof(ANIM_ITEMS) / sizeof(ANIM_ITEMS[0]);

void requestRender(bool full) {
  renderPending = true;
  renderFull = renderFull || full;
}

void go(Screen s, bool full) {
  screen = s;
  requestRender(full);
}

// ===================================================================== drawing
const bool BLACK = true, WHITE = false;

void drawHeader(const char* title, const char* right = nullptr) {
  epd.fillRect(0, 0, EPD42::W, 36, BLACK);
  epd.text(12, 8, title, 3, WHITE);
  if (right) epd.textRight(EPD42::W - 12, 12, right, 2, WHITE);
}

void drawHint(const char* hint) {
  epd.hline(0, 274, EPD42::W, BLACK);
  epd.textCentered(EPD42::W / 2, 282, hint, 2);
}

int signalBars(int rssi) {
  int d = rssi - cfg.threshold;
  return d >= 18 ? 4 : d >= 12 ? 3 : d >= 6 ? 2 : 1;
}

void drawBars(int x, int y, int bars) {
  for (int i = 0; i < 4; i++) {
    int h = 5 + i * 4;
    if (i < bars) epd.fillRect(x + i * 8, y + 20 - h, 6, h, BLACK);
    else epd.rect(x + i * 8, y + 20 - h, 6, h, 1, BLACK);
  }
}

// The two strings decide when the "Nearby" area is redrawn.
void nearbySigs(String& names, String& bars) {
  names = String(nb.ble) + "|" + String(nb.count) + "|" + String(cfg.threshold);
  bars = "";
  for (int i = 0; i < nb.n && i < 2; i++) {
    names += "|";
    names += nb.names[i];
    bars += String(signalBars(nb.rssi[i]));
  }
}

void drawNameBlock(int top, int height) {
  const char* name = cfg.name;
  const int len = strlen(name);
  const int maxW = EPD42::W - 20;
  int s1 = len ? maxW / (6 * len - 1) : 9;
  if (s1 > 9) s1 = 9;
  if (s1 < 1) s1 = 1;

  // Try two lines split at the space nearest the middle.
  int split = -1;
  for (int i = 0; i < len; i++)
    if (name[i] == ' ' && (split < 0 || abs(i - len / 2) < abs(split - len / 2))) split = i;
  if (split > 0 && s1 < 6) {
    char a[BADGE_NAME_MAX + 1], b[BADGE_NAME_MAX + 1];
    memcpy(a, name, split);
    a[split] = 0;
    strcpy(b, name + split + 1);
    int longest = max(strlen(a), strlen(b));
    int s2 = maxW / (6 * longest - 1);
    if (s2 > 9) s2 = 9;
    if (s2 * 16 > height) s2 = height / 16;
    if (s2 > s1) {
      const int total = 7 * s2 * 2 + 2 * s2;
      const int y = top + (height - total) / 2;
      epd.textCentered(EPD42::W / 2, y, a, s2);
      epd.textCentered(EPD42::W / 2, y + 9 * s2, b, s2);
      return;
    }
  }
  epd.textCentered(EPD42::W / 2, top + (height - 7 * s1) / 2, name, s1);
}

void drawBadge() {
  epd.fillRect(0, 0, EPD42::W, 74, BLACK);
  epd.textCentered(EPD42::W / 2, 8, "HELLO", 5, WHITE);
  epd.textCentered(EPD42::W / 2, 52, "my name is", 2, WHITE);
  drawNameBlock(78, 146);
  epd.fillRect(0, 226, EPD42::W, 2, BLACK);

  char line[48];
  if (nb.ble != 1) {
    epd.text(12, 240, "BLE offline", 2);
    epd.text(12, 266, nb.ble == 0 ? "(badge asleep)" : "(waiting for radio)", 2);
  } else if (nb.count == 0) {
    epd.text(12, 240, "No badges nearby", 2);
    snprintf(line, sizeof(line), "range: RSSI >= %d dBm", cfg.threshold);
    epd.text(12, 266, line, 2);
  } else {
    epd.text(12, 240, "NEARBY", 2);
    if (nb.count > 2) {
      snprintf(line, sizeof(line), "+%d", nb.count - 2);
      epd.text(12, 266, line, 2);
    }
    for (int i = 0; i < nb.n && i < 2; i++) {
      char nm[15];
      strncpy(nm, nb.names[i], 14);
      nm[14] = 0;
      epd.text(96, 240 + i * 26, nm, 2);
      drawBars(352, 236 + i * 26, signalBars(nb.rssi[i]));
    }
  }
}

void drawMenuList(const char* const* items, int count, int sel, int y0, int rowH,
                  const char* (*value)(int)) {
  for (int i = 0; i < count; i++) {
    const int y = y0 + i * rowH;
    const bool on = i == sel;
    if (on) epd.fillRect(4, y - 4, EPD42::W - 8, rowH - 2, BLACK);
    epd.text(16, y, items[i], 2, on ? WHITE : BLACK);
    const char* v = value ? value(i) : nullptr;
    if (v) epd.textRight(EPD42::W - 16, y, v, 2, on ? WHITE : BLACK);
  }
}

const char* menuValue(int i) {
  static char buf[16];
  switch (i) {
    case 2: snprintf(buf, sizeof(buf), "%d dBm", cfg.threshold); return buf;
    case 3: snprintf(buf, sizeof(buf), "%d", cfg.bright); return buf;
    case 4: return ">";
    default: return nullptr;
  }
}

const char* animValue(int i) {
  if (i >= 5) return nullptr;
  return (cfg.anim & (1 << i)) ? "ON" : "off";
}

void drawMenu() {
  drawHeader("MENU");
  drawMenuList(MENU_ITEMS, MENU_COUNT, menuIdx, 48, 28, menuValue);
  drawHint("UP/DN move  OK select  < back");
}

void drawAnim() {
  drawHeader("LED ANIMATIONS");
  drawMenuList(ANIM_ITEMS, ANIM_COUNT, animIdx, 52, 34, animValue);
  drawHint("OK toggle   < back");
}

void drawValue() {
  char buf[16];
  if (valueKind == VAL_THRESHOLD) {
    drawHeader("RSSI THRESHOLD");
    snprintf(buf, sizeof(buf), "%d", valueWork);
    epd.textCentered(EPD42::W / 2, 66, buf, 9);
    epd.textCentered(EPD42::W / 2, 140, "dBm", 3);
    epd.textCentered(EPD42::W / 2, 184, "Badges at or above this", 2);
    epd.textCentered(EPD42::W / 2, 206, "signal light the LEDs.", 2);
    epd.textCentered(EPD42::W / 2, 238, "-40 near  ...  -90 far", 2);
  } else {
    drawHeader("LED BRIGHTNESS");
    snprintf(buf, sizeof(buf), "%d", valueWork);
    epd.textCentered(EPD42::W / 2, 70, buf, 9);
    epd.textCentered(EPD42::W / 2, 150, "1 .. 64", 3);
    // Level bar
    epd.rect(40, 200, 320, 24, 2, BLACK);
    epd.fillRect(42, 202, 316 * valueWork / 64, 20, BLACK);
  }
  drawHint("UP/DN change OK save < cancel");
}

int charIndex(char c) {
  const char* p = strchr(CHARSET, c);
  return (p && c) ? (int)(p - CHARSET) : 0;
}

char stepChar(char c, int dir) {
  const int n = sizeof(CHARSET) - 1;
  return CHARSET[(charIndex(c) + dir + n) % n];
}

void drawName() {
  char right[8];
  snprintf(right, sizeof(right), "%d/%d", nameLen, BADGE_NAME_MAX);
  drawHeader("EDIT NAME", right);
  const int s = 3, pitch = 6 * s, x0 = (EPD42::W - BADGE_NAME_MAX * pitch) / 2, y = 120;
  for (int i = 0; i < nameLen; i++) {
    const int x = x0 + i * pitch;
    char str[2] = {nameWork[i], 0};
    if (i == cursor) {
      epd.fillRect(x - 2, y - 4, pitch, 7 * s + 8, BLACK);
      epd.text(x, y, str, s, WHITE);
    } else {
      epd.text(x, y, str, s);
      epd.hline(x, y + 7 * s + 3, 5 * s, BLACK);  // slot underline
    }
  }
  // Neighbouring characters above / below the cursor.
  const int cx = x0 + cursor * pitch + 5 * s / 2;
  char up[2] = {stepChar(nameWork[cursor], +1), 0};
  char dn[2] = {stepChar(nameWork[cursor], -1), 0};
  epd.textCentered(cx, 84, up[0] == ' ' ? "_" : up, 2);
  epd.textCentered(cx, 160, dn[0] == ' ' ? "_" : dn, 2);
  epd.textCentered(EPD42::W / 2, 200, "UP/DN letter   </> move", 2);
  epd.textCentered(EPD42::W / 2, 226, "space at end = shorter", 2);
  drawHint("OK save   hold < cancel");
}

void drawPhone() {
  drawHeader("NAME FROM PHONE");
  epd.text(12, 52, "1. Open a BLE app, e.g.", 2);
  epd.text(12, 74, "   nRF Connect", 2);
  epd.text(12, 100, "2. Connect to this badge:", 2);
  char nm[BADGE_NAME_MAX + 4];
  snprintf(nm, sizeof(nm), "   %s", cfg.name);
  epd.text(12, 122, nm, 2);
  epd.text(12, 148, "3. Write the new name as", 2);
  epd.text(12, 170, "   text to characteristic", 2);
  epd.text(12, 192, "   42d0a6e0-0002-...", 2);
  epd.text(12, 228, "Waiting (2 min)...", 2);
  drawHint("< cancel");
}

void drawConfirmOff() {
  drawHeader("SHUT DOWN");
  epd.textCentered(EPD42::W / 2, 70, "Power off Linux?", 3);
  epd.textCentered(EPD42::W / 2, 124, "BLE stops. To start again", 2);
  epd.textCentered(EPD42::W / 2, 148, "unplug and replug power.", 2);
  epd.textCentered(EPD42::W / 2, 200, "OK = shut down", 2);
  epd.textCentered(EPD42::W / 2, 226, "<  = cancel", 2);
}

// The Guide's advice, in large friendly letters.
void drawDontPanic(bool halted) {
  epd.roundRect(8, 8, EPD42::W - 16, EPD42::H - 16, 30, 6, BLACK);
  epd.textCentered(EPD42::W / 2, 36, "DON'T", 9);
  epd.textCentered(EPD42::W / 2, 116, "PANIC", 9);
  if (halted) {
    epd.textCentered(EPD42::W / 2, 214, "Linux is shut down.", 2);
    epd.textCentered(EPD42::W / 2, 240, "Safe to unplug.", 2);
  } else {
    epd.textCentered(EPD42::W / 2, 214, "Badge is sleeping.", 2);
    epd.textCentered(EPD42::W / 2, 240, "Hold OK to wake.", 2);
  }
}

void drawBoot() {
  epd.textCentered(EPD42::W / 2, 110, "Starting...", 4);
  epd.textCentered(EPD42::W / 2, 170, "waiting for Linux side", 2);
}

void drawScreen() {
  epd.clear();
  switch (screen) {
    case SCR_BOOT: drawBoot(); break;
    case SCR_BADGE: drawBadge(); break;
    case SCR_MENU: drawMenu(); break;
    case SCR_ANIM: drawAnim(); break;
    case SCR_NAME: drawName(); break;
    case SCR_VALUE: drawValue(); break;
    case SCR_PHONE: drawPhone(); break;
    case SCR_CONFIRM_OFF: drawConfirmOff(); break;
    case SCR_SLEEP: drawDontPanic(false); break;
    case SCR_HALTED: drawDontPanic(true); break;
  }
}

void serviceDisplay() {
  epd.service();
  if (renderPending && !epd.busy()) {
    drawScreen();
    if (!renderFull && !epd.changed()) {
      renderPending = false;
    } else if (epd.display(renderFull)) {
      renderPending = false;
      renderFull = false;
      if (screen == SCR_BADGE) {
        nearbySigs(shownNamesSig, shownBarsSig);
        lastNearbyRender = millis();
      }
    }
  }
  // Tell Linux to sleep / shut down only once DON'T PANIC is on the panel.
  if (pendingPower >= 0 && !renderPending && !epd.busy()) {
    Bridge.notify("badge_power", pendingPower);
    pendingPower = -1;
  }
}

// Redraws the "Nearby" area (partial refresh) when its content changed,
// rate limited so the badge does not keep flickering.
void serviceNearbyArea() {
  if (screen != SCR_BADGE || renderPending) return;
  String names, bars;
  nearbySigs(names, bars);
  const uint32_t since = millis() - lastNearbyRender;
  if ((names != shownNamesSig && since >= NEARBY_LIST_MIN_MS) ||
      (bars != shownBarsSig && since >= NEARBY_BARS_MIN_MS))
    requestRender(false);
}

// ===================================================================== actions
void enterSleep(bool halt) {
  fx.setEnabled(false);
  if (screen == SCR_PHONE) Bridge.notify("badge_phone_edit", 0);
  go(halt ? SCR_HALTED : SCR_SLEEP, true);
  pendingPower = halt ? 2 : 0;
}

void wake() {
  fx.setEnabled(true);
  pendingPower = -1;
  Bridge.notify("badge_power", 1);  // restart BLE right away
  go(SCR_BADGE, true);
}

void openValue(ValueKind k) {
  valueKind = k;
  valueOrig = valueWork = (k == VAL_THRESHOLD) ? cfg.threshold : cfg.bright;
  go(SCR_VALUE, false);
}

void openNameEditor() {
  memset(nameWork, ' ', BADGE_NAME_MAX);
  nameWork[BADGE_NAME_MAX] = 0;
  nameLen = strlen(cfg.name);
  memcpy(nameWork, cfg.name, nameLen);
  if (nameLen == 0) { nameWork[0] = 'A'; nameLen = 1; }
  cursor = 0;
  go(SCR_NAME, false);
}

void saveName() {
  // Trim leading and trailing spaces.
  int a = 0, b = nameLen;
  while (a < b && nameWork[a] == ' ') a++;
  while (b > a && nameWork[b - 1] == ' ') b--;
  if (b > a) {
    memcpy(cfg.name, nameWork + a, b - a);
    cfg.name[b - a] = 0;
    notifySettings();
  }
  go(SCR_BADGE, true);
}

void menuSelect() {
  switch (menuIdx) {
    case 0: openNameEditor(); break;
    case 1:
      phoneSince = millis();
      Bridge.notify("badge_phone_edit", 1);
      go(SCR_PHONE, false);
      break;
    case 2: openValue(VAL_THRESHOLD); break;
    case 3: openValue(VAL_BRIGHTNESS); break;
    case 4: animIdx = 0; go(SCR_ANIM, false); break;
    case 5: enterSleep(false); break;
    case 6: go(SCR_CONFIRM_OFF, false); break;
    default: go(SCR_BADGE, true); break;
  }
}

void handleKey(const KeyEvent& e) {
  const Key k = e.key;
  const bool press = e.type == EV_PRESS, hold = e.type == EV_LONG;
  switch (screen) {
    case SCR_BOOT:
      if (press && k == KEY_OK) go(SCR_BADGE, true);
      break;

    case SCR_BADGE:
      if (press && (k == KEY_OK || k == KEY_RIGHT)) { menuIdx = 0; go(SCR_MENU, false); }
      break;

    case SCR_MENU:
      if (!press) break;
      if (k == KEY_UP) { menuIdx = (menuIdx + MENU_COUNT - 1) % MENU_COUNT; requestRender(false); }
      else if (k == KEY_DOWN) { menuIdx = (menuIdx + 1) % MENU_COUNT; requestRender(false); }
      else if (k == KEY_OK || k == KEY_RIGHT) menuSelect();
      else if (k == KEY_LEFT) go(SCR_BADGE, true);
      break;

    case SCR_ANIM:
      if (!press) break;
      if (k == KEY_UP) { animIdx = (animIdx + ANIM_COUNT - 1) % ANIM_COUNT; requestRender(false); }
      else if (k == KEY_DOWN) { animIdx = (animIdx + 1) % ANIM_COUNT; requestRender(false); }
      else if ((k == KEY_OK || k == KEY_RIGHT) && animIdx < 5) {
        cfg.anim ^= (1 << animIdx);
        fx.setMask(cfg.anim);
        if ((cfg.anim & ANIM_COMET) && animIdx == 3) fx.triggerComet();  // preview
        notifySettings();
        requestRender(false);
      } else if (k == KEY_LEFT || k == KEY_OK || k == KEY_RIGHT) {
        go(SCR_MENU, false);
      }
      break;

    case SCR_VALUE: {
      if (!press) break;
      const int lo = valueKind == VAL_THRESHOLD ? THRESH_MIN : 1;
      const int hi = valueKind == VAL_THRESHOLD ? THRESH_MAX : 64;
      if (k == KEY_UP || k == KEY_DOWN) {
        valueWork = constrain(valueWork + (k == KEY_UP ? 1 : -1), lo, hi);
        if (valueKind == VAL_BRIGHTNESS) fx.setBrightness(valueWork);  // live preview
        requestRender(false);
      } else if (k == KEY_OK) {
        if (valueKind == VAL_THRESHOLD) cfg.threshold = valueWork;
        else cfg.bright = valueWork;
        notifySettings();
        go(SCR_MENU, false);
      } else if (k == KEY_LEFT) {
        if (valueKind == VAL_BRIGHTNESS) fx.setBrightness(cfg.bright);
        go(SCR_MENU, false);
      }
      break;
    }

    case SCR_NAME:
      if (hold && k == KEY_LEFT) { go(SCR_MENU, false); break; }  // cancel
      if (!press) break;
      if (k == KEY_UP || k == KEY_DOWN) {
        nameWork[cursor] = stepChar(nameWork[cursor], k == KEY_UP ? +1 : -1);
        requestRender(false);
      } else if (k == KEY_RIGHT) {
        if (cursor + 1 < BADGE_NAME_MAX) {
          cursor++;
          if (cursor >= nameLen) { nameWork[cursor] = ' '; nameLen = cursor + 1; }
          requestRender(false);
        }
      } else if (k == KEY_LEFT) {
        if (cursor > 0) {
          // Drop an empty trailing slot when moving back from it.
          if (cursor == nameLen - 1 && nameWork[cursor] == ' ') nameLen--;
          cursor--;
          requestRender(false);
        }
      } else if (k == KEY_OK) {
        saveName();
      }
      break;

    case SCR_PHONE:
      if (press && k == KEY_LEFT) {
        Bridge.notify("badge_phone_edit", 0);
        go(SCR_MENU, false);
      }
      break;

    case SCR_CONFIRM_OFF:
      if (press && k == KEY_OK) enterSleep(true);
      else if (press && k == KEY_LEFT) go(SCR_MENU, false);
      break;

    case SCR_SLEEP:
    case SCR_HALTED:
      if (hold && k == KEY_OK) wake();
      break;
  }
}

// ===================================================================== inbox
void applyIncoming() {
  Settings s;
  if (inSettings.take(s)) {
    const bool nameChanged = strcmp(s.name, cfg.name) != 0;
    const bool threshChanged = s.threshold != cfg.threshold;
    cfg = s;
    fx.setMask(cfg.anim);
    if (!(screen == SCR_VALUE && valueKind == VAL_BRIGHTNESS)) fx.setBrightness(cfg.bright);
    const bool first = !cfgLoaded;
    cfgLoaded = true;
    if (screen == SCR_BOOT) go(SCR_BADGE, true);
    else if (screen == SCR_PHONE && nameChanged) go(SCR_BADGE, true);  // phone wrote it
    else if (screen == SCR_BADGE && (nameChanged || first)) requestRender(true);
    else if (screen == SCR_BADGE && threshChanged) requestRender(false);
    else if (screen == SCR_MENU || screen == SCR_ANIM) requestRender(false);
  }

  Nearby v;
  if (inNearby.take(v)) {
    nb = v;
    fx.setProximity(nb.ble == 1 ? nb.count : 0, nb.strength);
    if (lastNewSeq >= 0 && nb.newSeq != lastNewSeq) fx.triggerComet();
    lastNewSeq = nb.newSeq;
  }
}

// ===================================================================== main
void setup() {
  Bridge.begin();
  Bridge.provide("badge_ping", rpcPing);
  Bridge.provide("badge_set_settings", rpcSetSettings);
  Bridge.provide("badge_set_nearby", rpcSetNearby);

  buttons.begin();
  strip.begin();
  strip.clear();
  strip.show();
  fx.setMask(cfg.anim);
  fx.setBrightness(cfg.bright);
  epd.begin();

  bootAt = lastKeyAt = millis();
  // Keep whatever the panel shows (e.g. DON'T PANIC) until Linux answers.
  Bridge.notify("badge_hello", 1);
  lastHelloAt = millis();
}

void loop() {
  const uint32_t now = millis();
  applyIncoming();

  if (!cfgLoaded && now - lastHelloAt > 3000) {
    Bridge.notify("badge_hello", 1);
    lastHelloAt = now;
  }
  if (screen == SCR_BOOT && now - bootAt > 20000) go(SCR_BADGE, true);

  KeyEvent e;
  while (buttons.poll(e)) {
    lastKeyAt = millis();
    handleKey(e);
  }

  // Leave menus after a minute without input.
  if ((screen == SCR_MENU || screen == SCR_ANIM || screen == SCR_NAME ||
       screen == SCR_VALUE || screen == SCR_CONFIRM_OFF) &&
      now - lastKeyAt > MENU_TIMEOUT_MS) {
    fx.setBrightness(cfg.bright);
    go(SCR_BADGE, true);
  }
  if (screen == SCR_PHONE && now - phoneSince > PHONE_TIMEOUT_MS) {
    Bridge.notify("badge_phone_edit", 0);
    go(SCR_BADGE, true);
  }

  serviceNearbyArea();
  serviceDisplay();
  fx.update();
  delay(2);
}
