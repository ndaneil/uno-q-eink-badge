// WS2812B driver for the Arduino UNO Q (STM32U585, Zephyr core).
//
// Bit-bangs the data pin with direct BSRR writes timed by the DWT cycle
// counter. Interrupts are masked for one LED at a time (24 bits = 30 us), so
// the Bridge UART and Zephyr keep running between LEDs; WS2812B only latches
// after > 280 us of low, so these short gaps are harmless.
//
// Every channel is hard-limited to MAX_LEVEL (64) here, whatever the caller
// asks for.
#pragma once
#include <Arduino.h>

class WS2812 {
 public:
  static constexpr uint8_t MAX_LEVEL = 64;
  static constexpr uint32_t GPIOB_BASE_ADDR = 0x42020400UL;  // STM32U5 GPIOB
  static constexpr uint32_t BSRR_OFFSET = 0x18;
  static constexpr uint16_t MAX_LEDS = 32;

  WS2812(uint8_t arduinoPin, uint8_t gpioBBit, uint16_t count)
      : arduinoPin_(arduinoPin), bit_(gpioBBit), count_(count) {}

  bool begin() {
    pinMode(arduinoPin_, OUTPUT);
    digitalWrite(arduinoPin_, LOW);
    memset(pixels_, 0, sizeof(pixels_));
    volatile uint32_t* DEMCR = reinterpret_cast<volatile uint32_t*>(0xE000EDFCUL);
    volatile uint32_t* DWT_CTRL = reinterpret_cast<volatile uint32_t*>(0xE0001000UL);
    *DEMCR |= (1UL << 24);  // TRCENA
    *DWT_CTRL |= 1UL;       // CYCCNTENA
    uint32_t a = cyccnt();
    for (volatile int i = 0; i < 100; i++) {}
    ok_ = cyccnt() != a;
    uint32_t hz = SystemCoreClock ? SystemCoreClock : 160000000UL;
    t0h_ = hz / 2500000UL;    // 0.40 us
    t1h_ = hz / 1250000UL;    // 0.80 us
    period_ = hz / 800000UL;  // 1.25 us
    return ok_;
  }

  bool ok() const { return ok_; }
  uint16_t count() const { return count_; }

  void setPixel(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
    if (i >= count_) return;
    pixels_[i * 3 + 0] = g > MAX_LEVEL ? MAX_LEVEL : g;  // wire order GRB
    pixels_[i * 3 + 1] = r > MAX_LEVEL ? MAX_LEVEL : r;
    pixels_[i * 3 + 2] = b > MAX_LEVEL ? MAX_LEVEL : b;
  }

  void clear() { memset(pixels_, 0, sizeof(pixels_)); }

  bool isDark() const {
    for (uint16_t i = 0; i < count_ * 3; i++) if (pixels_[i]) return false;
    return true;
  }

  void show() {
    if (!ok_) return;
    volatile uint32_t* bsrr =
        reinterpret_cast<volatile uint32_t*>(GPIOB_BASE_ADDR + BSRR_OFFSET);
    const uint32_t setMask = 1UL << bit_;
    const uint32_t clrMask = 1UL << (bit_ + 16);
    const uint32_t t0h = t0h_, t1h = t1h_, period = period_;

    for (uint16_t led = 0; led < count_; led++) {
      uint32_t primask;
      __asm volatile("mrs %0, primask\n cpsid i" : "=r"(primask)::"memory");
      uint32_t start = cyccnt() - period;  // first bit starts immediately
      for (uint8_t c = 0; c < 3; c++) {
        const uint8_t v = pixels_[led * 3 + c];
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
    }
    delayMicroseconds(300);  // latch
  }

 private:
  static inline uint32_t cyccnt() {
    return *reinterpret_cast<volatile uint32_t*>(0xE0001004UL);
  }

  uint8_t arduinoPin_;
  uint8_t bit_;
  uint16_t count_;
  bool ok_ = false;
  uint32_t t0h_ = 64, t1h_ = 128, period_ = 200;
  uint8_t pixels_[MAX_LEDS * 3];
};
