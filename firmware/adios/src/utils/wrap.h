// Word wrapping for the narrow LCD. Pure C++, host-tested (tests/host/test_utils.cpp).
//
// Rules (no non-space character is ever lost):
//  * the first line keeps its leading spaces (indentation); spaces at a wrap point are dropped
//  * a line breaks at the last space that lets the line fit in `w` columns
//  * a word longer than `w` is hard-broken at `w`
#pragma once
#include <stdint.h>

// Number of display lines for s[0..n) at width w (w >= 1).
uint8_t wrap_count(const char* s, uint8_t n, uint8_t w);

// Copies display line k (space padded to w chars, not NUL-terminated) into dst.
// Returns false when k is past the last line.
bool wrap_line(const char* s, uint8_t n, uint8_t w, uint8_t k, char* dst);
