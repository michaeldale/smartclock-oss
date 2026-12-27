#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include "pins.h"
#include "config.h"
#include "dome.h"

// The LEDs are wired in parallel, so one pixel of data sets all three.
static Adafruit_NeoPixel glow(1, PIN_LED, NEO_GRB + NEO_KHZ800);
static bool ready = false;

void domeBegin() {
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);   // never leave the buzzer driver switched on
  pinMode(PIN_BUTTON, INPUT);      // the touch chip drives this pin; GPIO16 has no pull-up
  glow.begin();
  glow.clear();
  glow.show();
  ready = true;
}

void click() {
  if (ready && cfg.click) tone(PIN_BUZZER, 1400, 30);
}

// Scales a gamma-corrected colour by level (0..255), keeping a lit channel lit so
// that dim night colours do not lose a component altogether.
static uint8_t scaled(uint8_t c, uint8_t level) {
  if (!c || !level) return 0;
  uint16_t v = (uint16_t(c) * level + 127) / 255;
  return v ? v : 1;
}

void glowUpdate(bool night) {
  static uint32_t shown = 0xffffffff, lastFrame = 0;
  if (!ready) return;
  uint32_t now = millis();
  if (now - lastFrame < 40) return;
  lastFrame = now;

  uint32_t rgb = 0;
  int percent = cfg.ledOn ? (night ? cfg.ledNight : cfg.ledBrightness) : 0;
  if (percent > 0) {
    uint32_t level = uint32_t(percent) * 255 / 100;
    if (!level) level = 1;
    uint32_t base;
    if (cfg.ledMode == GLOW_RAINBOW) {
      base = Adafruit_NeoPixel::ColorHSV(uint16_t(now * 65536ULL / 60000));   // one turn a minute
    } else {
      uint8_t r = cfg.ledColor >> 11 & 31, g = cfg.ledColor >> 5 & 63, b = cfg.ledColor & 31;
      base = Adafruit_NeoPixel::Color(r * 255 / 31, g * 255 / 63, b * 255 / 31);
    }
    if (cfg.ledMode == GLOW_BREATHE) {   // 6 s: down to about a tenth and back
      uint32_t wave = Adafruit_NeoPixel::sine8(uint8_t(now * 256ULL / 6000));
      level = level * (26 + wave * 229 / 255) / 255;
      if (!level) level = 1;
    }
    base = Adafruit_NeoPixel::gamma32(base);
    rgb = Adafruit_NeoPixel::Color(scaled(base >> 16, level), scaled(base >> 8, level), scaled(base, level));
  }
  if (rgb == shown) return;
  shown = rgb;
  glow.setPixelColor(0, rgb);
  glow.show();
}

// Tap is reported on release and hold as soon as it is long enough, so a hold never
// also counts as a tap. Contacts shorter than 15 ms are ignored.
TouchEvent touchPoll() {
  static bool down = false, held = false;
  static uint32_t since = 0;
  if (!ready) return TOUCH_NONE;
  uint32_t now = millis();
  bool touching = digitalRead(PIN_BUTTON) == LOW;
  if (touching && !down) { down = true; held = false; since = now; }
  else if (touching && !held && now - since >= 700) { held = true; return TOUCH_HOLD; }
  else if (!touching && down) {
    down = false;
    if (!held && now - since >= 15) return TOUCH_TAP;
  }
  return TOUCH_NONE;
}
