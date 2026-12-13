// Phase 8 robustness tests for AdiScript: random programs (token soup and raw bytes) and CORRUPT program stores
// (what an EEPROM looks like after a power loss in the middle of an edit). Invariants checked on every step:
//   - every store access is inside [0, size)           - the interpreter state never leaves its arrays (guard words)
//   - a PRINT never exceeds LANG_PRINT_MAX             - error codes are valid                - nothing crashes or hangs
// SOURCES: ../../firmware/adios/src/kernel/lang.cpp
// DEFINES: ADIOS_LANG=1
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "lang.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; if (fails < 20) std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::vector<uint8_t> ram;
static unsigned oob;
static uint8_t s_rd(uint16_t a) { if (a >= ram.size()) { oob++; return 0; } return ram[a]; }
static void s_wr(uint16_t a, uint8_t v) { if (a >= ram.size()) { oob++; return; } ram[a] = v; }

static unsigned long long rng = 88172645463325252ULL;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }

struct Guarded { uint32_t pre[4]; LangRun r; uint32_t post[4]; };
static bool guards_ok(const Guarded& g) {
  for (int i = 0; i < 4; i++) if (g.pre[i] != 0xDEADBEEF || g.post[i] != 0xFEEDFACE) return false;
  return true;
}
static unsigned long prints, bad_print;
static void e_print(void*, const char*, uint8_t n) { prints++; if (n > LANG_PRINT_MAX) bad_print++; }
static void e_led(void*, uint8_t, bool) {}
static void e_lcd(void*, const char*) {}
static uint16_t e_rnd(void*) { return (uint16_t)rnd(); }

// Runs a store for at most `cap` steps. Returns the last code.
static uint8_t run_store(const LangStore& st, int cap) {
  Guarded g; for (int i = 0; i < 4; i++) { g.pre[i] = 0xDEADBEEF; g.post[i] = 0xFEEDFACE; }
  LangEnv env = { &st, e_print, e_led, e_lcd, e_rnd, 0 };
  lang_start(&g.r, &st);
  uint8_t k = LR_RUN;
  for (int i = 0; i < cap; i++) {
    k = lang_step(&g.r, &env);
    if (!guards_ok(g)) { CHECK(false); return k; }
    if (g.r.gsp > LANG_GOSUB_MAX || g.r.fsp > LANG_FOR_MAX) { CHECK(false); return k; }
    if (k == LR_END) break;
    if (k == LR_ERROR) { CHECK(g.r.err >= 1 && g.r.err <= LE_FOR_FULL); char t[40]; CHECK(lang_error_text(g.r.err, t) < 25); break; }
  }
  return k;
}

static const char* TOK[] = { "PRINT", "LET", "IF", "THEN", "GOTO", "GOSUB", "RETURN", "FOR", "TO", "STEP", "NEXT", "SLEEP", "LED", "LCD",
  "REM", "END", "STOP", "AND", "OR", "NOT", "ABS(", "RND(", "(", ")", "=", "<>", "<", ">", "<=", ">=", "+", "-", "*", "/", "%", ";", ",", "\"", "\"x\"",
  "A", "B", "Z", "I", "0", "1", "10", "32767", "32768", "65535", "-32768", "99999999999", "R", "G", "  " };

static std::string soup(int n) {
  std::string s;
  for (int i = 0; i < n; i++) { s += TOK[rnd() % (sizeof(TOK) / sizeof(*TOK))]; if (rnd() & 1) s += ' '; }
  return s;
}

int main() {
  // 1. token-soup programs through the real editor
  for (int prog = 0; prog < 1500; prog++) {
    ram.assign(300, 0xFF); LangStore st = { 300, s_rd, s_wr };
    int lines = 1 + rnd() % 12;
    for (int l = 0; l < lines; l++) {
      std::string t = std::to_string(10 * (1 + rnd() % 20)) + " " + soup(1 + rnd() % 10);
      int8_t r = lang_edit(&st, t.c_str());
      CHECK(r == ES_OK || r == ES_FULL || r == ES_TOOLONG || r == ES_BADLINE);
    }
    run_store(st, 3000);
    CHECK(oob == 0);
    // the listing API must stay consistent with the count
    uint16_t cnt = lang_line_count(&st); char txt[LANG_LINE_MAX + 2];
    for (uint16_t i = 0; i <= cnt; i++) { uint16_t n = lang_get(&st, i, txt); CHECK((i < cnt) == (n != 0)); }
    CHECK(oob == 0);
  }
  // 2. raw random bytes as the whole store (corrupt EEPROM): every API stays inside the store and terminates
  for (int iter = 0; iter < 4000; iter++) {
    uint16_t size = (uint16_t)(1 + rnd() % 400);
    ram.assign(size, 0); for (auto& b : ram) b = (uint8_t)(rnd() % 4 == 0 ? 0xFF : rnd());
    LangStore st = { size, s_rd, s_wr };
    lang_used(&st); lang_line_count(&st);
    char txt[LANG_LINE_MAX + 8]; for (uint16_t i = 0; i < 4; i++) lang_get(&st, i, txt);
    run_store(st, 500);
    lang_edit(&st, "20 PRINT 1"); lang_edit(&st, "20");
    CHECK(oob == 0);
  }
  // 3. a valid program with ONE corrupted byte (single-bit damage, the realistic case)
  for (int iter = 0; iter < 3000; iter++) {
    ram.assign(200, 0xFF); LangStore st = { 200, s_rd, s_wr };
    lang_edit(&st, "10 FOR I=1 TO 3"); lang_edit(&st, "20 PRINT I*I; \"x\""); lang_edit(&st, "30 NEXT I"); lang_edit(&st, "40 GOSUB 100"); lang_edit(&st, "50 END"); lang_edit(&st, "100 PRINT ABS(-5)"); lang_edit(&st, "110 RETURN");
    ram[rnd() % 120] ^= (uint8_t)(1u << (rnd() % 8));
    run_store(st, 800);
    CHECK(oob == 0);
  }
  // 4. EEPROM wear: bytes whose value actually changes (the HAL writes only those) per kind of edit
  {
    ram.assign(1024, 0xFF); LangStore st = { 1024, s_rd, s_wr };
    auto changed = [&](const char* line) { std::vector<uint8_t> before = ram; lang_edit(&st, line); unsigned n = 0; for (size_t i = 0; i < ram.size(); i++) n += before[i] != ram[i]; return n; };
    for (int i = 1; i <= 30; i++) lang_edit(&st, (std::to_string(i * 10) + " PRINT " + std::to_string(i * 111)).c_str());
    unsigned used = lang_used(&st);
    unsigned w_append = changed("999 PRINT 1");
    unsigned w_same = changed("999 PRINT 1");                      // identical text again
    unsigned w_head = changed("5 PRINT 2");                        // insert in front: every later record moves
    unsigned w_del = changed("5");
    CHECK(w_same == 0);                                            // rewriting an identical line costs nothing
    CHECK(w_append <= 3 + 11 + 1);                                 // header + text + terminator
    CHECK(w_head <= used + 16 && w_del <= used + 16);              // worst case is one write per stored byte, never more
    std::printf("EEPROM wear (30-line program, %u bytes): append %u, identical %u, insert at head %u, delete at head %u changed bytes\n", used, w_append, w_same, w_head, w_del);
  }
  CHECK(bad_print == 0);
  std::printf("%d/%d fuzz-lang checks passed (%lu PRINT calls)\n", total - fails, total, prints);
  return fails ? 1 : 0;
}
