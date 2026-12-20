// Minimal WS2812B driver for the Arduino UNO Q (STM32U585, Zephyr core).
//
// No NeoPixel library is known to support the UNO Q Zephyr core, so this
// bit-bangs the data line with direct register writes, timed by the Cortex-M33
// DWT cycle counter, with interrupts masked for the duration of one frame
// (12 LEDs * 24 bit * 1.25 us = 360 us).
//
// Board wiring (from the KiCad PCB): DIN of D1 = Arduino D6 = PB1.
#pragma once
#include <Arduino.h>

class WS2812 {
 public:
  // STM32U5 GPIOB (non-secure alias) and its bit set/reset register.
  static constexpr uint32_t GPIOB_BASE_ADDR = 0x42020400UL;
  static constexpr uint32_t BSRR_OFFSET = 0x18;

  WS2812(uint8_t arduinoPin, uint8_t gpioBit, uint16_t count)
      : arduinoPin_(arduinoPin), bit_(gpioBit), count_(count) {}

  // Returns false if the cycle counter is not usable (timing impossible).
  bool begin() {
    pinMode(arduinoPin_, OUTPUT);
    digitalWrite(arduinoPin_, LOW);
    memset(pixels_, 0, sizeof(pixels_));

    // Enable trace + DWT cycle counter.
    volatile uint32_t* DEMCR = reinterpret_cast<volatile uint32_t*>(0xE000EDFCUL);
    volatile uint32_t* DWT_CTRL = reinterpret_cast<volatile uint32_t*>(0xE0001000UL);
    *DEMCR |= (1UL << 24);  // TRCENA
    *DWT_CTRL |= 1UL;       // CYCCNTENA
    uint32_t a = cyccnt();
    for (volatile int i = 0; i < 100; i++) {}
    ok_ = cyccnt() != a;

    uint32_t hz = SystemCoreClock ? SystemCoreClock : 160000000UL;
    t0h_ = hz / 2500000UL;   // 0.40 us
    t1h_ = hz / 1250000UL;   // 0.80 us
    period_ = hz / 800000UL; // 1.25 us
    return ok_;
  }

  bool ok() const { return ok_; }
  uint16_t count() const { return count_; }

  void setPixel(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
    if (i >= count_) return;
    pixels_[i * 3 + 0] = g;  // WS2812 wire order is GRB
    pixels_[i * 3 + 1] = r;
    pixels_[i * 3 + 2] = b;
  }

  void fill(uint8_t r, uint8_t g, uint8_t b) {
    for (uint16_t i = 0; i < count_; i++) setPixel(i, r, g, b);
  }

  void clear() { fill(0, 0, 0); }

  void show() {
    if (!ok_) return;
    volatile uint32_t* bsrr =
        reinterpret_cast<volatile uint32_t*>(GPIOB_BASE_ADDR + BSRR_OFFSET);
    const uint32_t setMask = 1UL << bit_;
    const uint32_t clrMask = 1UL << (bit_ + 16);
    const uint32_t t0h = t0h_, t1h = t1h_, period = period_;

    uint32_t primask;
    __asm volatile("mrs %0, primask\n cpsid i" : "=r"(primask)::"memory");

    uint32_t start = cyccnt();
    for (uint16_t n = 0; n < count_ * 3; n++) {
      uint8_t v = pixels_[n];
      for (uint8_t m = 0x80; m; m >>= 1) {
        while (cyccnt() - start < period) {}
        start = cyccnt();
        *bsrr = setMask;
        const uint32_t high = (v & m) ? t1h : t0h;
        while (cyccnt() - start < high) {}
        *bsrr = clrMask;
      }
    }
    while (cyccnt() - start < period) {}

    __asm volatile("msr primask, %0" ::"r"(primask) : "memory");
    delayMicroseconds(300);  // latch (> 280 us low)
  }

 private:
  static inline uint32_t cyccnt() {
    return *reinterpret_cast<volatile uint32_t*>(0xE0001004UL);
  }

  static constexpr uint16_t kMax = 32;
  uint8_t arduinoPin_;
  uint8_t bit_;
  uint16_t count_;
  bool ok_ = false;
  uint32_t t0h_ = 64, t1h_ = 128, period_ = 200;
  uint8_t pixels_[kMax * 3];
};
