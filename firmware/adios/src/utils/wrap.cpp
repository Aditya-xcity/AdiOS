#include "wrap.h"

// Finds the next display line starting at `pos`. On success sets *start/*len and
// returns the position where the following line search resumes; returns -1 at the end.
static int16_t next_line(const char* s, uint8_t n, uint8_t w, uint8_t pos,
                         uint8_t* start, uint8_t* len) {
  if (pos > 0) while (pos < n && s[pos] == ' ') pos++;       // drop spaces at a wrap point
  if (pos >= n) return -1;
  uint8_t remaining = (uint8_t)(n - pos);
  *start = pos;
  if (remaining <= w) { *len = remaining; return n; }
  uint8_t i = (uint8_t)(pos + w);                            // s[i] is the first char that does not fit
  while (i > pos && s[i] != ' ') i--;
  if (i > pos) { *len = (uint8_t)(i - pos); return i; }      // break at a space
  *len = w;                                                  // one long word: hard break
  return (int16_t)(pos + w);
}

uint8_t wrap_count(const char* s, uint8_t n, uint8_t w) {
  uint8_t count = 0, start, len;
  int16_t pos = 0;
  while ((pos = next_line(s, n, w, (uint8_t)pos, &start, &len)) >= 0) {
    if (++count == 255) break;
  }
  return count;
}

bool wrap_line(const char* s, uint8_t n, uint8_t w, uint8_t k, char* dst) {
  uint8_t start, len;
  int16_t pos = 0;
  for (uint8_t i = 0; i < w; i++) dst[i] = ' ';
  for (;;) {
    pos = next_line(s, n, w, (uint8_t)pos, &start, &len);
    if (pos < 0) return false;
    if (k == 0) {
      for (uint8_t i = 0; i < len; i++) dst[i] = s[start + i];
      return true;
    }
    k--;
  }
}
