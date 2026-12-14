#include "hal.h"

static uint32_t last_ms;
static uint32_t rem_ms;
static uint32_t up_s;

uint32_t hal_millis(void) { return millis(); }
uint32_t hal_micros(void) { return micros(); }

void hal_time_poll(void) {
  uint32_t now = millis();
  uint32_t d = now - last_ms;   // rollover-safe
  last_ms = now;
  rem_ms += d;
  if (rem_ms >= 1000UL) {
    up_s += rem_ms / 1000UL;
    rem_ms %= 1000UL;
  }
}

uint32_t hal_uptime_s(void) { return up_s; }
