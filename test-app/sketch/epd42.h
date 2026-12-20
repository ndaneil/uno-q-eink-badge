// Minimal driver for a 4.2" 400x300 black/white e-paper module with an
// SSD1683 controller (WeAct-style module, pin order BUSY RES D/C CS SCL SDA
// GND VCC, as on the board's EINK42 footprint).
//
// BUSY is NOT connected on the PCB, so the driver waits a fixed time after
// each refresh instead of polling BUSY. The refresh is non-blocking: call
// update(), then poll busy() / service() from loop().
#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "font5x7.h"

class EPD42 {
 public:
  static constexpr int W = 400;
  static constexpr int H = 300;
  static constexpr uint32_t BUF_SIZE = W * H / 8;  // 15000 bytes
  // Full refresh takes ~3.5 s on SSD1683; without BUSY we wait a bit longer.
  static constexpr uint32_t REFRESH_MS = 4500;

  EPD42(uint8_t rst, uint8_t dc, uint8_t cs) : rst_(rst), dc_(dc), cs_(cs) {}

  void begin() {
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
    pinMode(dc_, OUTPUT);
    digitalWrite(dc_, HIGH);
    pinMode(rst_, OUTPUT);
    digitalWrite(rst_, HIGH);
    SPI.begin();
    clear(true);
  }

  // ---- drawing into the frame buffer (black = true) ----
  void clear(bool white) { memset(buf_, white ? 0xFF : 0x00, BUF_SIZE); }

  void pixel(int x, int y, bool black) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    uint32_t i = (uint32_t)y * (W / 8) + (x >> 3);
    uint8_t m = 0x80 >> (x & 7);
    if (black) buf_[i] &= ~m; else buf_[i] |= m;
  }

  void fillRect(int x, int y, int w, int h, bool black) {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++) pixel(i, j, black);
  }

  void rect(int x, int y, int w, int h, int t, bool black) {
    fillRect(x, y, w, t, black);
    fillRect(x, y + h - t, w, t, black);
    fillRect(x, y, t, h, black);
    fillRect(x + w - t, y, t, h, black);
  }

  // Draws text with the 5x7 font scaled by `s`. Returns the end x.
  int text(int x, int y, const char* str, int s, bool black = true) {
    for (; *str; str++) {
      char c = *str;
      if (c >= 'a' && c <= 'z') c -= 32;
      if (c < 0x20 || c > 0x5A) c = '?';
      const uint8_t* g = FONT5X7[c - 0x20];
      for (int col = 0; col < 5; col++)
        for (int row = 0; row < 7; row++)
          if (g[col] & (1 << row)) fillRect(x + col * s, y + row * s, s, s, black);
      x += 6 * s;
    }
    return x;
  }

  static int textWidth(const char* str, int s) { return (int)strlen(str) * 6 * s - s; }

  void textCentered(int cx, int y, const char* str, int s, bool black = true) {
    text(cx - textWidth(str, s) / 2, y, str, s, black);
  }

  // ---- panel I/O ----
  bool busy() const { return refreshing_ && (millis() - refreshStart_ < REFRESH_MS); }

  // Puts the panel into deep sleep once a refresh has finished.
  void service() {
    if (refreshing_ && !busy()) {
      refreshing_ = false;
      cmd(0x10);
      data(0x01);  // deep sleep mode 1
    }
  }

  // Sends the frame buffer and starts a full refresh. Returns false if a
  // refresh is still running.
  bool update() {
    if (busy()) return false;
    refreshing_ = false;
    init();
    writeRam(0x26);  // "previous" RAM
    writeRam(0x24);  // black/white RAM
    cmd(0x22);
    data(0xF7);      // load temp + LUT, full update, power off after
    cmd(0x20);       // master activation
    refreshStart_ = millis();
    refreshing_ = true;
    return true;
  }

 private:
  void init() {
    // Hardware reset (also wakes from deep sleep).
    digitalWrite(rst_, LOW);
    delay(10);
    digitalWrite(rst_, HIGH);
    delay(20);
    cmd(0x12);  // SW reset
    delay(20);  // no BUSY pin: SSD1683 needs < 10 ms
    cmd(0x01);  // driver output control: 300 gate lines
    data((H - 1) & 0xFF);
    data((H - 1) >> 8);
    data(0x00);
    cmd(0x21);  // display update control 1: normal BW, bypass RED RAM as 0
    data(0x40);
    data(0x00);
    cmd(0x3C);  // border waveform
    data(0x05);
    cmd(0x18);  // internal temperature sensor
    data(0x80);
    cmd(0x11);  // data entry: X inc, Y inc
    data(0x03);
    cmd(0x44);  // RAM X window (bytes)
    data(0x00);
    data(W / 8 - 1);
    cmd(0x45);  // RAM Y window
    data(0x00);
    data(0x00);
    data((H - 1) & 0xFF);
    data((H - 1) >> 8);
  }

  void writeRam(uint8_t ramCmd) {
    cmd(0x4E);  // X address counter
    data(0x00);
    cmd(0x4F);  // Y address counter
    data(0x00);
    data(0x00);
    cmd(ramCmd);
    SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(dc_, HIGH);
    digitalWrite(cs_, LOW);
    for (uint32_t i = 0; i < BUF_SIZE; i++) SPI.transfer(buf_[i]);
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
  }

  void cmd(uint8_t c) { xfer(c, false); }
  void data(uint8_t d) { xfer(d, true); }

  void xfer(uint8_t v, bool isData) {
    SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
    digitalWrite(dc_, isData ? HIGH : LOW);
    digitalWrite(cs_, LOW);
    SPI.transfer(v);
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
  }

  uint8_t rst_, dc_, cs_;
  bool refreshing_ = false;
  uint32_t refreshStart_ = 0;
  uint8_t buf_[BUF_SIZE];
};
