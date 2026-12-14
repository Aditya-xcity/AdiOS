// Tiny allocation-free number formatting (avoids pulling in snprintf).
#pragma once
#include <stdint.h>

// Writes decimal digits of v at d, NUL-terminates, returns pointer to the NUL.
static inline char* fmt_u32(char* d, uint32_t v) {
  char tmp[10];
  uint8_t n = 0;
  do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
  while (n) *d++ = tmp[--n];
  *d = 0;
  return d;
}
