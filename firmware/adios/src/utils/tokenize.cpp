#include "tokenize.h"

int8_t tokenize_line(char* line, char** argv, uint8_t max_argv, uint8_t* argc) {
  char* p = line;
  uint8_t n = 0;
  *argc = 0;
  for (;;) {
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) break;
    if (n == max_argv) { *argc = n; return TOK_TOO_MANY; }
    if (*p == '"') {
      p++;
      argv[n++] = p;
      while (*p && *p != '"') p++;
      if (!*p) { *argc = n; return TOK_UNTERMINATED; }
      *p++ = 0;
    } else {
      argv[n++] = p;
      while (*p && *p != ' ' && *p != '\t') p++;
      if (*p) *p++ = 0;
    }
  }
  *argc = n;
  return TOK_OK;
}

bool parse_u16(const char* s, uint16_t* out) {
  if (!s || !*s) return false;
  uint32_t v = 0;
  while (*s) {
    if (*s < '0' || *s > '9') return false;
    v = v * 10 + (uint32_t)(*s - '0');
    if (v > 65535UL) return false;
    s++;
  }
  *out = (uint16_t)v;
  return true;
}
