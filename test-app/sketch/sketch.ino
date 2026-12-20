// UNO Q e-ink board - hardware self-test
//
// Pin map taken from the KiCad PCB (uno-q-eink.kicad_pcb):
//   Buttons (to GND, use internal pull-ups): SW6=D2, SW5=D3, SW4=D4, SW3=D5, SW2=D7
//   WS2812B chain D1..D12: DIN = D6 (PB1)
//   E-ink U1 (SSD1683, 400x300): RES=D8, D/C=D9, CS=D10, SCL=D13, SDA=D11, BUSY=n.c.
//
// On boot: LED test sequence, then the e-ink test screen is drawn. After that
// every button press lights all LEDs in that button's colour, is reported to
// the Python side over the Bridge, and is ticked off on the e-ink screen.

#include <Arduino_RouterBridge.h>
#include <atomic>
#include "ws2812.h"
#include "epd42.h"

// ---------------- hardware ----------------
static const uint8_t LED_PIN = 6;      // D6
static const uint8_t LED_GPIO_BIT = 1; // PB1
static const uint16_t LED_COUNT = 12;
static const uint8_t LED_LEVEL = 40;   // keep brightness/current modest

static const uint8_t EPD_RST = 8, EPD_DC = 9, EPD_CS = 10;

struct Button {
  uint8_t pin;
  const char* ref;
  const char* pinName;
  uint8_t r, g, b;
};
static const Button BUTTONS[] = {
  {2, "SW6", "D2", LED_LEVEL, 0, 0},
  {3, "SW5", "D3", 0, LED_LEVEL, 0},
  {4, "SW4", "D4", 0, 0, LED_LEVEL},
  {5, "SW3", "D5", LED_LEVEL, LED_LEVEL, 0},
  {7, "SW2", "D7", LED_LEVEL, 0, LED_LEVEL},
};
static const int NUM_BUTTONS = sizeof(BUTTONS) / sizeof(BUTTONS[0]);
static const uint8_t ALL_TESTED = (1 << NUM_BUTTONS) - 1;

WS2812 leds(LED_PIN, LED_GPIO_BIT, LED_COUNT);
EPD42 epd(EPD_RST, EPD_DC, EPD_CS);

// ---------------- state ----------------
// Bridge callbacks run on another thread than loop().
std::atomic<bool> selftestRequested{false};
std::atomic<uint8_t> testedMask{0};
std::atomic<uint8_t> pressedMask{0};

bool ledsOk = false;
bool screenDirty = false;
uint32_t refreshCount = 0;
bool stable[NUM_BUTTONS];
bool lastRaw[NUM_BUTTONS];
uint32_t lastChange[NUM_BUTTONS];

// ---------------- Bridge API (called from Python) ----------------
void rpcRunSelftest() { selftestRequested.store(true); }
int rpcTestedMask() { return testedMask.load(); }
int rpcPressedMask() { return pressedMask.load(); }
int rpcLedsOk() { return ledsOk ? 1 : 0; }

void logMsg(const String& s) {
  Monitor.println(s);
}

// ---------------- LED test ----------------
void ledSelftest() {
  if (!ledsOk) {
    logMsg("LED: DWT cycle counter not running - cannot drive WS2812");
    Bridge.notify("selftest_step", "leds", "fail: no cycle counter");
    return;
  }
  logMsg("LED: chase red / green / blue through D1..D12");
  const uint8_t colors[3][3] = {{LED_LEVEL, 0, 0}, {0, LED_LEVEL, 0}, {0, 0, LED_LEVEL}};
  for (auto& c : colors) {
    for (uint16_t i = 0; i < LED_COUNT; i++) {
      leds.clear();
      leds.setPixel(i, c[0], c[1], c[2]);
      leds.show();
      delay(60);
    }
  }
  logMsg("LED: all red, green, blue, white");
  for (auto& c : colors) {
    leds.fill(c[0], c[1], c[2]);
    leds.show();
    delay(400);
  }
  leds.fill(LED_LEVEL, LED_LEVEL, LED_LEVEL);
  leds.show();
  delay(400);
  leds.clear();
  leds.show();
  Bridge.notify("selftest_step", "leds", "done - check all 12 lit in every colour");
}

// ---------------- e-ink screen ----------------
void drawScreen() {
  const uint8_t tested = testedMask.load();
  epd.clear(true);

  // Border on the outermost pixels: checks the full 400x300 area is addressed.
  epd.rect(0, 0, EPD42::W, EPD42::H, 2, true);

  epd.textCentered(EPD42::W / 2, 14, "UNO Q HW TEST", 4);
  epd.textCentered(EPD42::W / 2, 54, "E-INK 400X300 OK", 2);

  // Button boxes
  epd.text(12, 84, "BUTTONS: PRESS EACH ONE", 2);
  const int bw = 68, bh = 80, gap = 10, x0 = 10, y0 = 108;
  for (int i = 0; i < NUM_BUTTONS; i++) {
    const int x = x0 + i * (bw + gap);
    const bool ok = tested & (1 << i);
    if (ok) epd.fillRect(x, y0, bw, bh, true);
    else epd.rect(x, y0, bw, bh, 3, true);
    epd.textCentered(x + bw / 2, y0 + 8, BUTTONS[i].ref, 2, !ok);
    epd.textCentered(x + bw / 2, y0 + 30, BUTTONS[i].pinName, 2, !ok);
    epd.textCentered(x + bw / 2, y0 + 54, ok ? "OK" : "--", 2, !ok);
  }

  char line[48];
  int n = 0;
  for (int i = 0; i < NUM_BUTTONS; i++) n += (tested >> i) & 1;
  if (tested == ALL_TESTED) snprintf(line, sizeof(line), "ALL BUTTONS OK");
  else snprintf(line, sizeof(line), "%d / %d BUTTONS TESTED", n, NUM_BUTTONS);
  epd.textCentered(EPD42::W / 2, 200, line, 2);

  snprintf(line, sizeof(line), "LEDS: 12X WS2812B ON D6 %s", ledsOk ? "" : "- FAIL");
  epd.text(12, 228, line, 2);

  // Pattern strip: checkerboard, stripes and solid block.
  const int py = 254, ph = 32;
  for (int y = 0; y < ph; y++)
    for (int x = 0; x < 120; x++)
      epd.pixel(12 + x, py + y, ((x >> 2) + (y >> 2)) & 1);
  for (int x = 0; x < 120; x += 4) epd.fillRect(140 + x, py, 2, ph, true);
  epd.fillRect(268, py, 50, ph, true);
  snprintf(line, sizeof(line), "#%lu", (unsigned long)refreshCount + 1);
  epd.text(326, py + 10, line, 2);
}

void requestScreen() { screenDirty = true; }

void serviceScreen() {
  epd.service();
  if (screenDirty && !epd.busy()) {
    drawScreen();
    if (epd.update()) {
      screenDirty = false;
      refreshCount++;
      logMsg("EPD: refresh #" + String(refreshCount) + " started");
      Bridge.notify("selftest_step", "eink", "refresh " + String(refreshCount));
    }
  }
}

// ---------------- buttons ----------------
void showButtonLeds() {
  const uint8_t p = pressedMask.load();
  if (p == 0) {
    leds.clear();
  } else {
    // Split the ring between the pressed buttons' colours.
    int ids[NUM_BUTTONS], k = 0;
    for (int i = 0; i < NUM_BUTTONS; i++) if (p & (1 << i)) ids[k++] = i;
    for (uint16_t j = 0; j < LED_COUNT; j++) {
      const Button& b = BUTTONS[ids[j * k / LED_COUNT]];
      leds.setPixel(j, b.r, b.g, b.b);
    }
  }
  leds.show();
}

void pollButtons() {
  const uint32_t now = millis();
  bool changed = false;
  for (int i = 0; i < NUM_BUTTONS; i++) {
    const bool raw = digitalRead(BUTTONS[i].pin) == LOW;  // active low
    if (raw != lastRaw[i]) {
      lastRaw[i] = raw;
      lastChange[i] = now;
    }
    if (raw != stable[i] && now - lastChange[i] > 25) {
      stable[i] = raw;
      changed = true;
      const uint8_t bit = 1 << i;
      if (raw) {
        pressedMask.fetch_or(bit);
        if (!(testedMask.fetch_or(bit) & bit)) requestScreen();
      } else {
        pressedMask.fetch_and(~bit);
      }
      logMsg(String(BUTTONS[i].ref) + " (" + BUTTONS[i].pinName + ") " +
          (raw ? "pressed" : "released"));
      Bridge.notify("button_event", i, String(BUTTONS[i].ref), raw);
    }
  }
  if (changed) showButtonLeds();
}

// ---------------- main ----------------
void runSelftest() {
  logMsg("=== self-test start ===");
  testedMask.store(0);
  ledSelftest();
  requestScreen();
}

void setup() {
  Bridge.begin();
  Monitor.begin();
  Bridge.provide("run_selftest", rpcRunSelftest);
  Bridge.provide("tested_mask", rpcTestedMask);
  Bridge.provide("pressed_mask", rpcPressedMask);
  Bridge.provide("leds_ok", rpcLedsOk);

  for (int i = 0; i < NUM_BUTTONS; i++) {
    pinMode(BUTTONS[i].pin, INPUT_PULLUP);
    stable[i] = lastRaw[i] = false;
    lastChange[i] = 0;
  }

  ledsOk = leds.begin();
  epd.begin();
  runSelftest();
}

void loop() {
  if (selftestRequested.exchange(false)) runSelftest();
  pollButtons();
  serviceScreen();
  delay(5);
}
