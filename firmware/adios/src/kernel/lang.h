// AdiScript: a small line-numbered BASIC-style language, interpreted on the Arduino (phase 4).
//
//   10 FOR I = 1 TO 5
//   20 PRINT "square of "; I; " is "; I * I
//   30 NEXT I
//   40 END
//
// Values are 16-bit signed integers (arithmetic wraps; / and % by zero are errors). Variables A..Z.
// Statements: LET (or A=expr), PRINT, IF expr THEN n, IF expr GOTO n, GOTO n, GOSUB n, RETURN,
// FOR v = a TO b [STEP s] / NEXT [v], SLEEP ms, LED R|G expr, LCD "text", REM, END (STOP).
// Expressions: + - * / %  = <> < > <= >=  AND OR NOT  unary -  ( )  numbers, variables, ABS(x), RND(n).
//
// The program lives in a byte store (the EEPROM on the board, a RAM array in the host tests) as records
// [len][number lo][number hi][text...], ended by len = 0. The interpreter reads it one line at a time, so no
// program is ever copied to SRAM. A run is a scheduler task: each callback executes a few lines and returns.
//
// Pure C++ (no Arduino dependency): host unit-tested. Hardware effects go through LangEnv.
#pragma once
#include <stdint.h>

#define LANG_LINE_MAX   60        // characters of text per line
#define LANG_PRINT_MAX  40        // characters one PRINT statement can produce (longer output is cut)
#define LANG_GOSUB_MAX  4
#define LANG_FOR_MAX    4
#define LANG_EXPR_DEPTH 10        // nesting of parentheses/unary operators: bounds the C++ stack

enum {
  LE_OK = 0, LE_SYNTAX = 1, LE_DIV0 = 2, LE_NOLINE = 3, LE_GOSUB_FULL = 4, LE_RETURN = 5,
  LE_NEXT = 6, LE_RANGE = 7, LE_DEEP = 8, LE_FOR_FULL = 9
};

// ---- program store -----------------------------------------------------------------------------------
struct LangStore {
  uint16_t size;                                   // bytes available
  uint8_t  (*rd)(uint16_t addr);
  void     (*wr)(uint16_t addr, uint8_t v);        // should write only if the value changes (EEPROM wear)
};

enum { LS_OK = 0, LS_FULL = -1, LS_BADLINE = -2, LS_TOOLONG = -3 };
// "10 print 1" -> stores line 10; "10" alone deletes it; the list stays sorted by number (1..65535).
int8_t   lang_edit(const LangStore* st, const char* raw);
void     lang_clear(const LangStore* st);
uint16_t lang_used(const LangStore* st);           // bytes in use (incl. terminator)
uint16_t lang_line_count(const LangStore* st);
// Line `idx` (0-based, in number order): returns its number (0 if idx is past the end) and copies the text.
uint16_t lang_get(const LangStore* st, uint16_t idx, char* text);

// ---- execution ----------------------------------------------------------------------------------------
struct LangEnv {
  const LangStore* store;
  void (*print)(void* ctx, const char* text, uint8_t n);   // one PRINT statement = one call, no newline in text
  void (*led)(void* ctx, uint8_t led, bool on);
  void (*lcd)(void* ctx, const char* text);
  uint16_t (*rnd)(void* ctx);
  void* ctx;
};

struct LangRun {
  int16_t  var[26];
  uint16_t pc;                 // address of the next line record
  uint16_t cur_line;           // number of the line being executed (for error reports)
  uint16_t sleep_ms;           // set when a step asks to sleep
  uint16_t gosub[LANG_GOSUB_MAX];
  uint16_t for_pc[LANG_FOR_MAX];
  int16_t  for_limit[LANG_FOR_MAX], for_step[LANG_FOR_MAX];
  uint8_t  for_var[LANG_FOR_MAX];
  uint8_t  gsp, fsp;
  uint8_t  err;
};

enum { LR_RUN = 0, LR_SLEEP = 1, LR_END = 2, LR_ERROR = 3 };

void    lang_start(LangRun* r, const LangStore* st);            // clears variables, pc at the first line
// Executes one line (or finishes). LR_SLEEP: sleep r->sleep_ms, then call again. LR_ERROR: r->err / r->cur_line.
uint8_t lang_step(LangRun* r, const LangEnv* env);
uint8_t lang_error_text(uint8_t err, char* out);                // copies the message (at most 24 chars + NUL) into out; returns its length
