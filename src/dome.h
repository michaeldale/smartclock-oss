#pragma once
#include <time.h>

// Extras on the AliExpress glass dome clock that the SD Pro does not have:
// a capacitive touch pad, a buzzer, and three WS2812 LEDs that share one data line
// (one behind the display, two in the base), so they always show the same colour.

enum GlowMode { GLOW_SOLID = 0, GLOW_BREATHE = 1, GLOW_RAINBOW = 2, GLOW_MODES = 3 };
enum TouchEvent { TOUCH_NONE, TOUCH_TAP, TOUCH_HOLD };

void domeBegin();             // after the display: hardware SPI claims the LED pin as MISO
void glowUpdate(bool night);  // call every loop; writes to the LEDs only on a change
TouchEvent touchPoll();       // call every loop: GPIO16 has no interrupt
void click();                 // short beep, if enabled in the settings
