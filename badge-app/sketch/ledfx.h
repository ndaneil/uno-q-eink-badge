// LED animations for the 12-LED WS2812B chain.
//
// Layers, from bottom to top:
//   1. Idle         (no badge in range): rainbow and/or breathe, or dark
//   2. Proximity    (a badge in range):  pulse (rate/depth follow signal
//                                        strength) or, if pulse is off, a
//                                        static bar graph of the strength
//   3. Comet        (a new badge entered range): 3 laps around the ring
//   4. Sparkle      random white twinkles on top of everything
//
// Brightness is 1..64 and every channel is clamped to 64 in the driver.
#pragma once
#include <Arduino.h>
#include <math.h>
#include "ws2812.h"

enum AnimBits : uint8_t {
  ANIM_RAINBOW = 1,
  ANIM_BREATHE = 2,
  ANIM_PULSE = 4,
  ANIM_COMET = 8,
  ANIM_SPARKLE = 16,
};

class LedFx {
 public:
  static constexpr uint32_t FRAME_MS = 25;  // 40 fps
  static constexpr uint32_t COMET_MS = 1800;

  explicit LedFx(WS2812& strip) : strip_(strip) {}

  void setMask(uint8_t m) { mask_ = m; }
  uint8_t mask() const { return mask_; }
  void setBrightness(uint8_t b) { bright_ = b < 1 ? 1 : (b > 64 ? 64 : b); }
  void setEnabled(bool on) { enabled_ = on; }

  // count: badges in range, strength: dB above threshold.
  void setProximity(uint8_t count, uint8_t strength) {
    count_ = count;
    strength_ = strength > 30 ? 30 : strength;
  }

  void triggerComet() {
    if (mask_ & ANIM_COMET) cometStart_ = millis() | 1;
  }

  void update() {
    const uint32_t now = millis();
    if (now - lastFrame_ < FRAME_MS) return;
    lastFrame_ = now;
    const uint16_t n = strip_.count();
    float rgb[32][3];
    for (uint16_t i = 0; i < n; i++) rgb[i][0] = rgb[i][1] = rgb[i][2] = 0;

    if (enabled_) {
      if (count_ > 0) proximityLayer(rgb, n, now);
      else idleLayer(rgb, n, now);
      cometLayer(rgb, n, now);
      sparkleLayer(rgb, n);
    }

    // Scale 0..1 floats to brightness and only push when something changed.
    bool changed = false;
    for (uint16_t i = 0; i < n; i++) {
      uint8_t c[3];
      for (int k = 0; k < 3; k++) {
        float v = rgb[i][k];
        v = v < 0 ? 0 : (v > 1 ? 1 : v);
        c[k] = (uint8_t)(v * bright_ + 0.5f);
        if (c[k] != last_[i][k]) changed = true;
        last_[i][k] = c[k];
      }
      strip_.setPixel(i, c[0], c[1], c[2]);
    }
    if (changed) strip_.show();
  }

 private:
  static void hsv(float h, float v, float out[3]) {
    h = fmodf(h, 1.0f) * 6.0f;
    const int i = (int)h;
    const float f = h - i, q = v * (1 - f), t = v * f;
    switch (i) {
      case 0: out[0] = v; out[1] = t; out[2] = 0; break;
      case 1: out[0] = q; out[1] = v; out[2] = 0; break;
      case 2: out[0] = 0; out[1] = v; out[2] = t; break;
      case 3: out[0] = 0; out[1] = q; out[2] = v; break;
      case 4: out[0] = t; out[1] = 0; out[2] = v; break;
      default: out[0] = v; out[1] = 0; out[2] = q; break;
    }
  }

  void idleLayer(float rgb[][3], uint16_t n, uint32_t now) {
    const bool rainbow = mask_ & ANIM_RAINBOW, breathe = mask_ & ANIM_BREATHE;
    if (!rainbow && !breathe) return;
    float env = 1.0f;
    if (breathe) env = 0.08f + 0.92f * (0.5f - 0.5f * cosf(now * (2 * PI / 5000.0f)));
    for (uint16_t i = 0; i < n; i++) {
      if (rainbow) {
        hsv(now / 8000.0f + (float)i / n, env, rgb[i]);
      } else {  // calm teal breathing
        rgb[i][0] = 0;
        rgb[i][1] = 0.55f * env;
        rgb[i][2] = 1.0f * env;
      }
    }
  }

  void proximityLayer(float rgb[][3], uint16_t n, uint32_t now) {
    const float s = strength_ / 30.0f;  // 0..1
    if (mask_ & ANIM_PULSE) {
      const float hz = 0.6f + 2.4f * s;
      phase_ += hz * (now - lastPulse_) / 1000.0f;
      lastPulse_ = now;
      phase_ = fmodf(phase_, 1.0f);
      const float depth = 0.35f + 0.65f * s;
      const float env = (1 - depth) + depth * (0.5f - 0.5f * cosf(2 * PI * phase_));
      for (uint16_t i = 0; i < n; i++) {
        rgb[i][0] = 0.15f * env;
        rgb[i][1] = 1.0f * env;
        rgb[i][2] = 0.35f * env;
      }
    } else {
      lastPulse_ = now;
      const uint16_t lit = 1 + (uint16_t)(s * (n - 1) + 0.5f);
      for (uint16_t i = 0; i < lit && i < n; i++) {
        rgb[i][0] = 0.15f;
        rgb[i][1] = 1.0f;
        rgb[i][2] = 0.35f;
      }
    }
  }

  void cometLayer(float rgb[][3], uint16_t n, uint32_t now) {
    if (!cometStart_) return;
    const uint32_t t = now - cometStart_;
    if (t >= COMET_MS || !(mask_ & ANIM_COMET)) {
      cometStart_ = 0;
      return;
    }
    const float head = (float)t / COMET_MS * 3.0f * n;  // 3 laps
    for (uint16_t i = 0; i < n; i++) {
      float d = head - i;
      while (d < 0) d += n;
      d = fmodf(d, (float)n);
      if (d < 5.0f) {
        const float v = 1.0f - d / 5.0f;
        rgb[i][0] = rgb[i][0] * (1 - v) + 0.6f * v;
        rgb[i][1] = rgb[i][1] * (1 - v) + 0.8f * v;
        rgb[i][2] = rgb[i][2] * (1 - v) + 1.0f * v;
      }
    }
  }

  void sparkleLayer(float rgb[][3], uint16_t n) {
    if (!(mask_ & ANIM_SPARKLE)) return;
    if (random(100) < 12) spark_[random(n)] = 1.0f;
    for (uint16_t i = 0; i < n; i++) {
      for (int k = 0; k < 3; k++) rgb[i][k] += spark_[i];
      spark_[i] *= 0.82f;
      if (spark_[i] < 0.02f) spark_[i] = 0;
    }
  }

  WS2812& strip_;
  uint8_t mask_ = ANIM_BREATHE | ANIM_PULSE | ANIM_COMET;
  uint8_t bright_ = 32;
  bool enabled_ = true;
  uint8_t count_ = 0, strength_ = 0;
  uint32_t lastFrame_ = 0, cometStart_ = 0, lastPulse_ = 0;
  float phase_ = 0;
  float spark_[32] = {0};
  uint8_t last_[32][3] = {{0}};
};
