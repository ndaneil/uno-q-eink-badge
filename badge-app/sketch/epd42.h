// Driver for the 4.2" 400x300 black/white e-paper module (SSD1683
// controller, WeAct-style pinout BUSY RES D/C CS SCL SDA GND VCC).
//
// * Full refresh: flashes the panel, clears ghosting (~3.5 s).
// * Partial refresh: only changed pixels switch, no flashing (~0.5 s).
//   The controller compares the "new" RAM (0x24) with the "previous" RAM
//   (0x26). The MCU keeps both images, so every partial update rewrites both
//   RAMs and does not depend on RAM retention through sleep / reset.
//
// BUSY is not connected on this PCB, so both refreshes wait a fixed time.
// If partial updates come out garbled, raise PARTIAL_MS.
//
// Refreshes are non-blocking: display() starts one, busy() reports whether
// it is still running, service() must be called from loop().
#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "font5x7.h"

class EPD42 {
 public:
  static constexpr int W = 400;
  static constexpr int H = 300;
  static constexpr int ROW_BYTES = W / 8;
  static constexpr uint32_t BUF_SIZE = ROW_BYTES * H;  // 15000 bytes
  static constexpr uint32_t FULL_MS = 4500;
  static constexpr uint32_t PARTIAL_MS = 700;
  static constexpr uint32_t SLEEP_AFTER_MS = 5000;     // idle -> deep sleep
  static constexpr uint16_t MAX_PARTIALS = 30;         // then force a full

  EPD42(uint8_t rst, uint8_t dc, uint8_t cs) : rst_(rst), dc_(dc), cs_(cs) {}

  void begin() {
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
    pinMode(dc_, OUTPUT);
    digitalWrite(dc_, HIGH);
    pinMode(rst_, OUTPUT);
    digitalWrite(rst_, HIGH);
    SPI.begin();
    clear();
  }

  // ------------------------------------------------------------ drawing
  // Colour: true = black, false = white.
  void clear(bool black = false) { memset(buf_, black ? 0x00 : 0xFF, BUF_SIZE); }

  void pixel(int x, int y, bool black) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    uint32_t i = (uint32_t)y * ROW_BYTES + (x >> 3);
    uint8_t m = 0x80 >> (x & 7);
    if (black) buf_[i] &= ~m; else buf_[i] |= m;
  }

  void fillRect(int x, int y, int w, int h, bool black) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++) pixel(i, j, black);
  }

  void hline(int x, int y, int w, bool black) { fillRect(x, y, w, 1, black); }

  void rect(int x, int y, int w, int h, int t, bool black) {
    fillRect(x, y, w, t, black);
    fillRect(x, y + h - t, w, t, black);
    fillRect(x, y, t, h, black);
    fillRect(x + w - t, y, t, h, black);
  }

  // Rounded rectangle outline of thickness t and corner radius r.
  void roundRect(int x, int y, int w, int h, int r, int t, bool black) {
    for (int j = 0; j < h; j++) {
      for (int i = 0; i < w; i++) {
        int cx = i < r ? r - i : (i >= w - r ? i - (w - r - 1) : 0);
        int cy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        bool inside, inner;
        if (cx && cy) {
          int d2 = cx * cx + cy * cy;
          inside = d2 <= r * r;
          inner = d2 <= (r - t) * (r - t);
        } else {
          inside = true;
          inner = i >= t && i < w - t && j >= t && j < h - t;
        }
        if (inside && !inner) pixel(x + i, y + j, black);
      }
    }
  }

  // ------------------------------------------------------------ text
  static int textWidth(const char* s, int scale) {
    int n = (int)strlen(s);
    return n ? n * 6 * scale - scale : 0;
  }

  // Draws text with the 5x7 font scaled by `scale`. For scale >= 3 the
  // diagonal steps are smoothed so big letters look friendlier.
  int text(int x, int y, const char* s, int scale, bool black = true) {
    for (; *s; s++) {
      drawChar(x, y, *s, scale, black);
      x += 6 * scale;
    }
    return x;
  }

  void textCentered(int cx, int y, const char* s, int scale, bool black = true) {
    text(cx - textWidth(s, scale) / 2, y, s, scale, black);
  }

  void textRight(int rx, int y, const char* s, int scale, bool black = true) {
    text(rx - textWidth(s, scale), y, s, scale, black);
  }

  // ------------------------------------------------------------ refresh
  bool busy() const { return busy_ && (int32_t)(millis() - busyUntil_) < 0; }

  void service() {
    if (busy_ && !busy()) {
      busy_ = false;
      idleSince_ = millis();
    }
    if (!busy_ && awake_ && millis() - idleSince_ > SLEEP_AFTER_MS) sleep();
  }

  // Starts a refresh of the current frame buffer. Returns false while a
  // previous refresh is still running (call again later).
  bool display(bool full) {
    if (busy()) return false;
    if (!prevValid_ || partials_ >= MAX_PARTIALS) full = true;
    if (!awake_) wake();

    if (full) {
      cmd(0x3C); data(0x05);              // border follows LUT
      cmd(0x21); data(0x40); data(0x00);  // ignore 0x26 RAM: plain full update
      writeRam(0x26, buf_);
      writeRam(0x24, buf_);
      cmd(0x22); data(0xF7);              // clk+analog on, load LUT, mode 1, off
      cmd(0x20);
      startBusy(FULL_MS);
      partials_ = 0;
    } else {
      cmd(0x3C); data(0x80);              // border: keep as is
      cmd(0x21); data(0x00); data(0x00);  // compare 0x24 (new) vs 0x26 (old)
      writeRam(0x26, prev_);
      writeRam(0x24, buf_);
      cmd(0x22); data(0xFC);              // clk+analog on, load LUT, mode 2
      cmd(0x20);
      startBusy(PARTIAL_MS);
      partials_++;
    }
    memcpy(prev_, buf_, BUF_SIZE);
    prevValid_ = true;
    return true;
  }

  const uint8_t* buffer() const { return buf_; }

  // True if the frame buffer differs from what is on the panel.
  bool changed() const { return !prevValid_ || memcmp(prev_, buf_, BUF_SIZE) != 0; }

  void sleep() {
    if (!awake_ || busy()) return;
    cmd(0x10); data(0x01);  // deep sleep mode 1
    awake_ = false;
  }

 private:
  void drawChar(int x, int y, char c, int s, bool black) {
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t* g = FONT5X7[c - 0x20];
    auto on = [&](int col, int row) -> bool {
      if (col < 0 || col > 4 || row < 0 || row > 7) return false;
      return g[col] & (1 << row);
    };
    for (int col = 0; col < 5; col++) {
      for (int row = 0; row < 8; row++) {
        const int px = x + col * s, py = y + row * s;
        if (on(col, row)) {
          fillRect(px, py, s, s, black);
          continue;
        }
        if (s < 3) continue;
        // Smooth diagonals: fill the corner of an empty cell whose two
        // orthogonal neighbours on that corner are both set.
        const bool l = on(col - 1, row), r = on(col + 1, row);
        const bool u = on(col, row - 1), d = on(col, row + 1);
        for (int dy = 0; dy < s; dy++) {
          for (int dx = 0; dx < s; dx++) {
            bool fill = (l && u && dx + dy < s - 1) ||
                        (r && u && (s - 1 - dx) + dy < s - 1) ||
                        (l && d && dx + (s - 1 - dy) < s - 1) ||
                        (r && d && (s - 1 - dx) + (s - 1 - dy) < s - 1);
            if (fill) pixel(px + dx, py + dy, black);
          }
        }
      }
    }
  }

  void startBusy(uint32_t ms) {
    busy_ = true;
    busyUntil_ = millis() + ms;
  }

  void wake() {
    digitalWrite(rst_, LOW);
    delay(10);
    digitalWrite(rst_, HIGH);
    delay(20);
    cmd(0x12);  // SW reset (< 10 ms on SSD1683; no BUSY pin)
    delay(20);
    cmd(0x01);  // driver output control: 300 gate lines
    data((H - 1) & 0xFF);
    data((H - 1) >> 8);
    data(0x00);
    cmd(0x18);  // internal temperature sensor
    data(0x80);
    cmd(0x11);  // data entry mode: X inc, Y inc
    data(0x03);
    cmd(0x44);  // RAM X window (bytes)
    data(0x00);
    data(ROW_BYTES - 1);
    cmd(0x45);  // RAM Y window
    data(0x00);
    data(0x00);
    data((H - 1) & 0xFF);
    data((H - 1) >> 8);
    awake_ = true;
  }

  void writeRam(uint8_t ramCmd, const uint8_t* src) {
    cmd(0x4E); data(0x00);              // X counter
    cmd(0x4F); data(0x00); data(0x00);  // Y counter
    cmd(ramCmd);
    uint8_t row[ROW_BYTES];
    SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
    digitalWrite(dc_, HIGH);
    digitalWrite(cs_, LOW);
    for (int y = 0; y < H; y++) {
      // transfer() overwrites its buffer with MISO data, so send a copy.
      memcpy(row, src + y * ROW_BYTES, ROW_BYTES);
      SPI.transfer(row, ROW_BYTES);
    }
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
  }

  void cmd(uint8_t c) { xfer(c, false); }
  void data(uint8_t d) { xfer(d, true); }

  void xfer(uint8_t v, bool isData) {
    SPI.beginTransaction(SPISettings(8000000, MSBFIRST, SPI_MODE0));
    digitalWrite(dc_, isData ? HIGH : LOW);
    digitalWrite(cs_, LOW);
    SPI.transfer(v);
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
  }

  uint8_t rst_, dc_, cs_;
  bool awake_ = false;
  bool busy_ = false;
  bool prevValid_ = false;
  uint16_t partials_ = 0;
  uint32_t busyUntil_ = 0;
  uint32_t idleSince_ = 0;
  uint8_t buf_[BUF_SIZE];
  uint8_t prev_[BUF_SIZE];
};
