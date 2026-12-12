// Rollover-safe interval test. Pure C: unit-tested on the host (tests/host).
// Unsigned subtraction makes this correct across the 2^32 ms (~49.7 day) wrap,
// provided the real interval is < 2^31 ms.
#pragma once
#include <stdint.h>

static inline int time_elapsed(uint32_t now, uint32_t start, uint32_t dur) {
  return (uint32_t)(now - start) >= dur;
}
