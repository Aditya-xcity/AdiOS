#include "lang.h"
#if ADIOS_LANG
#include <string.h>
#include "../utils/pgm_compat.h"

// ======================================================================= program store
// Record: [len][num lo][num hi][text (len-3 bytes)], len >= 4. A zero length byte ends the program.
// Anything that is not a plausible length (0xFF in fresh EEPROM) also reads as "end", so an erased chip is an empty program.
#define REC_HDR 3

static uint16_t rec_len_at(const LangStore* st, uint16_t a) {
  if (a >= st->size) return 0;
  uint8_t l = st->rd(a);
  if (l < REC_HDR + 1 || l > REC_HDR + LANG_LINE_MAX || (uint32_t)a + l >= st->size) return 0;
  return l;
}
static uint16_t rec_num(const LangStore* st, uint16_t a) { return (uint16_t)(st->rd(a + 1) | (st->rd(a + 2) << 8)); }

static uint16_t end_addr(const LangStore* st) {                       // address of the terminator
  uint16_t a = 0, l;
  while ((l = rec_len_at(st, a)) != 0) a = (uint16_t)(a + l);
  return a;
}
uint16_t lang_used(const LangStore* st) { return (uint16_t)(end_addr(st) + 1); }

uint16_t lang_line_count(const LangStore* st) {
  uint16_t a = 0, l, n = 0;
  while ((l = rec_len_at(st, a)) != 0) { a = (uint16_t)(a + l); n++; }
  return n;
}

void lang_clear(const LangStore* st) { st->wr(0, 0); }

uint16_t lang_get(const LangStore* st, uint16_t idx, char* text) {
  uint16_t a = 0, l;
  while ((l = rec_len_at(st, a)) != 0) {
    if (idx-- == 0) {
      for (uint8_t i = 0; i < l - REC_HDR; i++) text[i] = (char)st->rd(a + REC_HDR + i);
      text[l - REC_HDR] = 0;
      return rec_num(st, a);
    }
    a = (uint16_t)(a + l);
  }
  return 0;
}

int8_t lang_edit(const LangStore* st, const char* raw) {
  while (*raw == ' ') raw++;
  uint32_t num = 0;
  const char* p = raw;
  while (*p >= '0' && *p <= '9') { num = num * 10 + (uint8_t)(*p - '0'); if (num > 65535) return ES_BADLINE; p++; }
  if (p == raw || num == 0) return ES_BADLINE;
  while (*p == ' ') p++;
  uint8_t tl = (uint8_t)strlen(p);
  while (tl && p[tl - 1] == ' ') tl--;
  if (tl > LANG_LINE_MAX) return ES_TOOLONG;

  // find the insertion point: first record with number >= num
  uint16_t a = 0, l, old_len = 0;
  while ((l = rec_len_at(st, a)) != 0) {
    uint16_t n = rec_num(st, a);
    if (n == num) { old_len = l; break; }
    if (n > num) break;
    a = (uint16_t)(a + l);
  }
  uint16_t end = end_addr(st);
  uint16_t new_len = tl ? (uint16_t)(REC_HDR + tl) : 0;
  int32_t used_after = (int32_t)end + 1 - old_len + new_len;
  if (used_after > st->size) return ES_FULL;
  if (!tl && !old_len) return ES_OK;                                   // deleting a line that is not there

  uint16_t tail_from = (uint16_t)(a + old_len), tail_len = (uint16_t)(end + 1 - tail_from);   // tail includes the terminator
  uint16_t tail_to = (uint16_t)(a + new_len);
  if (tail_to < tail_from) { for (uint16_t i = 0; i < tail_len; i++) st->wr(tail_to + i, st->rd(tail_from + i)); }          // shrink: move left
  else if (tail_to > tail_from) { for (uint16_t i = tail_len; i > 0; i--) st->wr(tail_to + i - 1, st->rd(tail_from + i - 1)); }  // grow: move right
  if (tl) {
    st->wr(a, (uint8_t)new_len); st->wr(a + 1, (uint8_t)num); st->wr(a + 2, (uint8_t)(num >> 8));
    for (uint8_t i = 0; i < tl; i++) st->wr(a + REC_HDR + i, (uint8_t)p[i]);
  }
  return ES_OK;
}

// ======================================================================= interpreter
struct Cur {                      // parse cursor over one line of text
  const char* p;
  LangRun* r;
  const LangEnv* env;
  uint8_t depth;
};

static void fail(Cur* c, uint8_t e) { if (!c->r->err) c->r->err = e; }
static void skip(Cur* c) { while (*c->p == ' ') c->p++; }
static bool alnum(char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'); }
static char up(char ch) { return (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch; }

// Matches a keyword (case-insensitive) that is not followed by a letter/digit; advances past it.
static bool kw(Cur* c, const char* word) {
  skip(c);
  const char* q = c->p;
  while (*word) { if (up(*q) != *word) return false; q++; word++; }
  if (alnum(*q)) return false;
  c->p = q;
  return true;
}
static bool is_letter(char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'); }

static int16_t expr(Cur* c);

static int16_t primary(Cur* c) {
  skip(c);
  char ch = *c->p;
  if (ch >= '0' && ch <= '9') {
    uint32_t v = 0;
    while (*c->p >= '0' && *c->p <= '9') { v = v * 10 + (uint8_t)(*c->p++ - '0'); if (v > 32767) { fail(c, LE_RANGE); return 0; } }
    return (int16_t)v;
  }
  if (ch == '(') {
    if (++c->depth > LANG_EXPR_DEPTH) { fail(c, LE_DEEP); return 0; }
    c->p++;
    int16_t v = expr(c);
    skip(c);
    if (*c->p != ')') { fail(c, LE_SYNTAX); return 0; }
    c->p++; c->depth--;
    return v;
  }
  if (is_letter(ch)) {
    if (kw(c, "ABS") || kw(c, "RND")) {                          // function: name already consumed, look back one word
      bool is_abs = up(c->p[-2]) == 'B';                         // "ABS" ends in S with B before it; "RND" ends in D
      skip(c);
      if (*c->p != '(') { fail(c, LE_SYNTAX); return 0; }
      if (++c->depth > LANG_EXPR_DEPTH) { fail(c, LE_DEEP); return 0; }
      c->p++;
      int16_t v = expr(c);
      skip(c);
      if (*c->p != ')') { fail(c, LE_SYNTAX); return 0; }
      c->p++; c->depth--;
      if (is_abs) return v < 0 ? (int16_t)-v : v;
      if (v <= 0) { fail(c, LE_RANGE); return 0; }               // RND(n): 0..n-1
      return (int16_t)(c->env->rnd(c->env->ctx) % (uint16_t)v);
    }
    if (alnum(c->p[1])) { fail(c, LE_SYNTAX); return 0; }          // variables are single letters
    int16_t v = c->r->var[up(ch) - 'A'];
    c->p++;
    return v;
  }
  fail(c, LE_SYNTAX);
  return 0;
}

static int16_t unary(Cur* c) {
  skip(c);
  if (*c->p == '-') {
    if (++c->depth > LANG_EXPR_DEPTH) { fail(c, LE_DEEP); return 0; }
    c->p++;
    int16_t v = unary(c);
    c->depth--;
    return (int16_t)(0 - v);
  }
  if (*c->p == '+') { c->p++; return unary(c); }
  return primary(c);
}

static int16_t term(Cur* c) {
  int16_t v = unary(c);
  for (;;) {
    skip(c);
    char op = *c->p;
    if (op != '*' && op != '/' && op != '%') return v;
    c->p++;
    int16_t w = unary(c);
    if (c->r->err) return 0;
    if (op == '*') v = (int16_t)((int32_t)v * w);
    else if (w == 0) { fail(c, LE_DIV0); return 0; }
    else if (op == '/') v = (int16_t)((int32_t)v / w);
    else v = (int16_t)((int32_t)v % w);
  }
}

static int16_t sum(Cur* c) {
  int16_t v = term(c);
  for (;;) {
    skip(c);
    char op = *c->p;
    if (op != '+' && op != '-') return v;
    c->p++;
    int16_t w = term(c);
    v = (int16_t)(op == '+' ? (int32_t)v + w : (int32_t)v - w);
  }
}

static int16_t cmp(Cur* c) {
  int16_t v = sum(c);
  skip(c);
  char a = c->p[0], b = c->p[1];
  uint8_t op = 0, n = 1;
  if (a == '=') op = 1;
  else if (a == '<' && b == '>') { op = 2; n = 2; }
  else if (a == '<' && b == '=') { op = 5; n = 2; }
  else if (a == '>' && b == '=') { op = 6; n = 2; }
  else if (a == '<') op = 3;
  else if (a == '>') op = 4;
  if (!op) return v;
  c->p += n;
  int16_t w = sum(c);
  switch (op) {
    case 1: return v == w;
    case 2: return v != w;
    case 3: return v < w;
    case 4: return v > w;
    case 5: return v <= w;
    default: return v >= w;
  }
}

static int16_t not_(Cur* c) {
  if (kw(c, "NOT")) {
    if (++c->depth > LANG_EXPR_DEPTH) { fail(c, LE_DEEP); return 0; }
    int16_t v = not_(c);
    c->depth--;
    return v == 0;
  }
  return cmp(c);
}
static int16_t and_(Cur* c) {
  int16_t v = not_(c);
  while (kw(c, "AND")) { int16_t w = not_(c); v = (v != 0) && (w != 0); }
  return v;
}
static int16_t expr(Cur* c) {
  int16_t v = and_(c);
  while (kw(c, "OR")) { int16_t w = and_(c); v = (v != 0) || (w != 0); }
  return v;
}

// ---------------------------------------------------------------------------- lines and control flow
static bool find_line(const LangStore* st, uint16_t num, uint16_t* addr) {
  uint16_t a = 0, l;
  while ((l = rec_len_at(st, a)) != 0) {
    if (rec_num(st, a) == num) { *addr = a; return true; }
    a = (uint16_t)(a + l);
  }
  return false;
}

static bool line_number(Cur* c, uint16_t* out) {                 // a literal line number (GOTO 100)
  skip(c);
  if (*c->p < '0' || *c->p > '9') { fail(c, LE_SYNTAX); return false; }
  uint32_t v = 0;
  while (*c->p >= '0' && *c->p <= '9') { v = v * 10 + (uint8_t)(*c->p++ - '0'); if (v > 65535) { fail(c, LE_NOLINE); return false; } }
  *out = (uint16_t)v;
  return true;
}

static bool jump(Cur* c, uint16_t num) {
  uint16_t a;
  if (!find_line(c->env->store, num, &a)) { fail(c, LE_NOLINE); return false; }
  c->r->pc = a;
  return true;
}

static void at_end(Cur* c) { skip(c); if (*c->p && !c->r->err) fail(c, LE_SYNTAX); }

void lang_start(LangRun* r, const LangStore*) { memset(r, 0, sizeof(*r)); }

static const char err_msgs[] PROGMEM = "OK\0SYNTAX\0DIV BY 0\0NO SUCH LINE\0GOSUB DEPTH\0RETURN WITHOUT GOSUB\0NEXT WITHOUT FOR\0VALUE RANGE\0TOO DEEP\0FOR DEPTH";

uint8_t lang_error_text(uint8_t e, char* out) {
  const char* t = err_msgs;
  if (e > LE_FOR_FULL) e = LE_SYNTAX;
  while (e--) { while (PGM_B(t)) t++; t++; }
  uint8_t n = 0;
  while (PGM_B(t) && n < 24) out[n++] = (char)PGM_B(t++);
  out[n] = 0;
  return n;
}

uint8_t lang_step(LangRun* r, const LangEnv* env) {
  const LangStore* st = env->store;
  uint16_t l = rec_len_at(st, r->pc);
  if (!l) return LR_END;                                           // ran off the end
  char line[LANG_LINE_MAX + 1];
  uint8_t tl = (uint8_t)(l - REC_HDR);
  for (uint8_t i = 0; i < tl; i++) line[i] = (char)st->rd(r->pc + REC_HDR + i);
  line[tl] = 0;
  r->cur_line = rec_num(st, r->pc);
  r->pc = (uint16_t)(r->pc + l);                                   // default: fall through to the next line
  r->sleep_ms = 0;
  r->err = 0;
  Cur c = { line, r, env, 0 };
  skip(&c);

  if (!*c.p || kw(&c, "REM")) return LR_RUN;
  if (kw(&c, "END") || kw(&c, "STOP")) { at_end(&c); return r->err ? LR_ERROR : LR_END; }

  if (kw(&c, "PRINT")) {
    char out[LANG_PRINT_MAX];
    uint8_t n = 0;
    skip(&c);
    while (*c.p && !r->err) {
      if (*c.p == '"') {
        c.p++;
        while (*c.p && *c.p != '"') { if (n < sizeof(out)) out[n++] = *c.p; c.p++; }
        if (*c.p != '"') { fail(&c, LE_SYNTAX); break; }
        c.p++;
      } else {
        int16_t v = expr(&c);
        if (r->err) break;
        char tmp[7]; uint8_t k = 0;
        uint16_t u = v < 0 ? (uint16_t)(0 - (uint16_t)v) : (uint16_t)v;
        do { tmp[k++] = (char)('0' + u % 10); u /= 10; } while (u);
        if (v < 0 && n < sizeof(out)) out[n++] = '-';
        while (k && n < sizeof(out)) out[n++] = tmp[--k];
      }
      skip(&c);
      if (*c.p == ';') { c.p++; skip(&c); }
      else if (*c.p == ',') { c.p++; if (n < sizeof(out)) out[n++] = ' '; skip(&c); }
      else break;
    }
    at_end(&c);
    if (r->err) return LR_ERROR;
    env->print(env->ctx, out, n);
    return LR_RUN;
  }

  if (kw(&c, "GOTO")) { uint16_t t; if (line_number(&c, &t)) { at_end(&c); if (!r->err) jump(&c, t); } return r->err ? LR_ERROR : LR_RUN; }
  if (kw(&c, "GOSUB")) {
    uint16_t t;
    if (line_number(&c, &t)) {
      at_end(&c);
      if (!r->err) {
        if (r->gsp >= LANG_GOSUB_MAX) fail(&c, LE_GOSUB_FULL);
        else { uint16_t back = r->pc; if (jump(&c, t)) r->gosub[r->gsp++] = back; }
      }
    }
    return r->err ? LR_ERROR : LR_RUN;
  }
  if (kw(&c, "RETURN")) {
    at_end(&c);
    if (!r->err) { if (!r->gsp) fail(&c, LE_RETURN); else r->pc = r->gosub[--r->gsp]; }
    return r->err ? LR_ERROR : LR_RUN;
  }
  if (kw(&c, "IF")) {
    int16_t cond = expr(&c);
    uint16_t t = 0;
    if (!r->err) {
      if (!kw(&c, "THEN") && !kw(&c, "GOTO")) fail(&c, LE_SYNTAX);
      else if (line_number(&c, &t)) { at_end(&c); if (!r->err && cond) jump(&c, t); }
    }
    return r->err ? LR_ERROR : LR_RUN;
  }
  if (kw(&c, "FOR")) {
    skip(&c);
    if (!is_letter(*c.p) || alnum(c.p[1])) { fail(&c, LE_SYNTAX); return LR_ERROR; }
    uint8_t v = (uint8_t)(up(*c.p) - 'A'); c.p++;
    skip(&c);
    if (*c.p != '=') { fail(&c, LE_SYNTAX); return LR_ERROR; }
    c.p++;
    int16_t start = expr(&c);
    if (r->err) return LR_ERROR;
    if (!kw(&c, "TO")) { fail(&c, LE_SYNTAX); return LR_ERROR; }
    int16_t limit = expr(&c);
    int16_t step = 1;
    if (!r->err && kw(&c, "STEP")) step = expr(&c);
    at_end(&c);
    if (r->err) return LR_ERROR;
    if (step == 0) { fail(&c, LE_RANGE); return LR_ERROR; }
    uint8_t k = 0;
    while (k < r->fsp && r->for_var[k] != v) k++;                  // re-entering a loop with the same variable replaces it
    if (k == r->fsp) { if (r->fsp >= LANG_FOR_MAX) { fail(&c, LE_FOR_FULL); return LR_ERROR; } r->fsp++; }
    r->fsp = (uint8_t)(k + 1);                                     // inner loops above it are abandoned
    r->var[v] = start;
    r->for_var[k] = v; r->for_limit[k] = limit; r->for_step[k] = step; r->for_pc[k] = r->pc;
    bool done = step > 0 ? start > limit : start < limit;          // a loop whose range is empty never runs: skip to its NEXT
    if (done) {
      uint16_t a = r->pc, ln;
      uint8_t nest = 0;
      while ((ln = rec_len_at(st, a)) != 0) {
        char t2[LANG_LINE_MAX + 1];
        for (uint8_t i = 0; i < ln - REC_HDR; i++) t2[i] = (char)st->rd(a + REC_HDR + i);
        t2[ln - REC_HDR] = 0;
        Cur d = { t2, r, env, 0 };
        a = (uint16_t)(a + ln);
        if (kw(&d, "FOR")) nest++;
        else if (kw(&d, "NEXT")) { if (!nest) { r->pc = a; r->fsp = k; return LR_RUN; } nest--; }
      }
      fail(&c, LE_NEXT);
      return LR_ERROR;
    }
    return LR_RUN;
  }
  if (kw(&c, "NEXT")) {
    skip(&c);
    uint8_t v = 255;
    if (is_letter(*c.p) && !alnum(c.p[1])) { v = (uint8_t)(up(*c.p) - 'A'); c.p++; }
    at_end(&c);
    if (r->err) return LR_ERROR;
    if (!r->fsp) { fail(&c, LE_NEXT); return LR_ERROR; }
    uint8_t k = (uint8_t)(r->fsp - 1);
    if (v != 255) { while (k < 255 && r->for_var[k] != v) k--; if (k == 255 || k >= r->fsp) { fail(&c, LE_NEXT); return LR_ERROR; } }
    int32_t nv = (int32_t)r->var[r->for_var[k]] + r->for_step[k];
    bool go = r->for_step[k] > 0 ? nv <= r->for_limit[k] : nv >= r->for_limit[k];
    if (go) { r->var[r->for_var[k]] = (int16_t)nv; r->pc = r->for_pc[k]; r->fsp = (uint8_t)(k + 1); }
    else r->fsp = k;
    return LR_RUN;
  }
  if (kw(&c, "SLEEP")) {
    int16_t ms = expr(&c);
    at_end(&c);
    if (!r->err && (ms < 0)) fail(&c, LE_RANGE);
    if (r->err) return LR_ERROR;
    r->sleep_ms = (uint16_t)ms;
    return ms ? LR_SLEEP : LR_RUN;
  }
  if (kw(&c, "LED")) {
    skip(&c);
    char w = up(*c.p);
    if ((w != 'R' && w != 'G') || alnum(c.p[1])) { fail(&c, LE_SYNTAX); return LR_ERROR; }
    c.p++;
    int16_t v = expr(&c);
    at_end(&c);
    if (r->err) return LR_ERROR;
    env->led(env->ctx, w == 'G', v != 0);
    return LR_RUN;
  }
  if (kw(&c, "LCD")) {
    skip(&c);
    char out[17];
    uint8_t n = 0;
    if (*c.p == '"') {
      c.p++;
      while (*c.p && *c.p != '"') { if (n < 16) out[n++] = *c.p; c.p++; }
      if (*c.p != '"') { fail(&c, LE_SYNTAX); return LR_ERROR; }
      c.p++;
    } else {
      int16_t v = expr(&c);
      if (r->err) return LR_ERROR;
      char tmp[7]; uint8_t k = 0;
      uint16_t u = v < 0 ? (uint16_t)(0 - (uint16_t)v) : (uint16_t)v;
      do { tmp[k++] = (char)('0' + u % 10); u /= 10; } while (u);
      if (v < 0) out[n++] = '-';
      while (k && n < 16) out[n++] = tmp[--k];
    }
    out[n] = 0;
    at_end(&c);
    if (r->err) return LR_ERROR;
    env->lcd(env->ctx, out);
    return LR_RUN;
  }

  // assignment: [LET] V = expr
  kw(&c, "LET");
  skip(&c);
  if (is_letter(*c.p) && !alnum(c.p[1])) {
    uint8_t v = (uint8_t)(up(*c.p) - 'A'); c.p++;
    skip(&c);
    if (*c.p == '=') {
      c.p++;
      int16_t val = expr(&c);
      at_end(&c);
      if (!r->err) r->var[v] = val;
      return r->err ? LR_ERROR : LR_RUN;
    }
  }
  fail(&c, LE_SYNTAX);
  return LR_ERROR;
}

#endif  // ADIOS_LANG
