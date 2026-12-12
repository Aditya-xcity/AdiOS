// Host tests for the AdiScript interpreter and its program store.
// SOURCES: ../../firmware/adios/src/kernel/lang.cpp
// DEFINES: ADIOS_LANG=1
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "lang.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::vector<uint8_t> ram;
static uint8_t s_rd(uint16_t a) { return ram[a]; }
static void s_wr(uint16_t a, uint8_t v) { ram[a] = v; }
static LangStore store(uint16_t size = 400) { ram.assign(size, 0xFF); return LangStore{size, s_rd, s_wr}; }

struct Out {
  std::string text; std::vector<std::string> lines; std::string lcd;
  int led[2] = {-1, -1};
  uint16_t seed = 1;
};
static void e_print(void* c, const char* t, uint8_t n) { Out* o = (Out*)c; o->lines.push_back(std::string(t, n)); o->text += std::string(t, n) + "\n"; }
static void e_led(void* c, uint8_t l, bool on) { ((Out*)c)->led[l] = on; }
static void e_lcd(void* c, const char* t) { ((Out*)c)->lcd = t; }
static uint16_t e_rnd(void* c) { Out* o = (Out*)c; o->seed = (uint16_t)(o->seed * 25173 + 13849); return (uint16_t)(o->seed >> 1); }

// Runs the stored program to its end; returns the final LR_* code. A step limit guards the test itself.
static uint8_t run(const LangStore& st, Out& o, LangRun* r, int max_steps = 100000, uint32_t* slept = nullptr) {
  LangEnv env = { &st, e_print, e_led, e_lcd, e_rnd, &o };
  lang_start(r, &st);
  for (int i = 0; i < max_steps; i++) {
    uint8_t k = lang_step(r, &env);
    if (k == LR_SLEEP && slept) *slept += r->sleep_ms;
    if (k == LR_END || k == LR_ERROR) return k;
  }
  return LR_RUN;
}
static void load(const LangStore& st, std::initializer_list<const char*> lines) {
  lang_clear(&st);
  for (const char* l : lines) CHECK(lang_edit(&st, l) == LS_OK);
}
// one-line program printing an expression
static std::string eval(const char* expr_text, uint8_t* err = nullptr) {
  LangStore st = store();
  std::string line = std::string("10 PRINT ") + expr_text;
  lang_clear(&st); lang_edit(&st, line.c_str());
  Out o; LangRun r; uint8_t k = run(st, o, &r);
  if (err) *err = k == LR_ERROR ? r.err : 0;
  return o.lines.empty() ? std::string("<none>") : o.lines[0];
}

static void test_expressions() {
  CHECK(eval("1+2*3") == "7");
  CHECK(eval("(1+2)*3") == "9");
  CHECK(eval("10-3-2") == "5");                          // left associative
  CHECK(eval("100/7") == "14");
  CHECK(eval("-100/7") == "-14");                        // truncates toward zero
  CHECK(eval("-7%3") == "-1");
  CHECK(eval("7%-3") == "1");
  CHECK(eval("2*-3") == "-6");
  CHECK(eval("--5") == "5");
  CHECK(eval("1<2") == "1" && eval("2<1") == "0" && eval("2<=2") == "1" && eval("3>=4") == "0" && eval("3<>3") == "0" && eval("3=3") == "1");
  CHECK(eval("1 AND 0") == "0" && eval("1 AND 2") == "1" && eval("0 OR 0") == "0" && eval("0 OR 5") == "1" && eval("NOT 0") == "1" && eval("NOT 7") == "0");
  CHECK(eval("1 OR 0 AND 0") == "1");                    // AND binds tighter than OR
  CHECK(eval("NOT 1 = 2") == "1");                       // NOT binds looser than comparison
  CHECK(eval("1+1=2") == "1");
  CHECK(eval("32767") == "32767");
  CHECK(eval("32767+1") == "-32768");                    // 16-bit wraparound
  CHECK(eval("-32767-2") == "32767");
  CHECK(eval("300*300") == "24464");                     // 90000 mod 65536, as int16
  CHECK(eval("ABS(-5)") == "5" && eval("ABS(5)") == "5" && eval("abs ( -9 )") == "9");
  CHECK(eval("a") == "0");                               // variables start at 0
  uint8_t e;
  eval("1/0", &e); CHECK(e == LE_DIV0);
  eval("1%0", &e); CHECK(e == LE_DIV0);
  eval("1+", &e); CHECK(e == LE_SYNTAX);
  eval("(1+2", &e); CHECK(e == LE_SYNTAX);
  eval("1 2", &e); CHECK(e == LE_SYNTAX);
  eval("AB", &e); CHECK(e == LE_SYNTAX);                 // variables are single letters
  eval("32768", &e); CHECK(e == LE_RANGE);
  eval("RND(0)", &e); CHECK(e == LE_RANGE);
  std::string deep(LANG_EXPR_DEPTH + 2, '('); deep += "1"; deep += std::string(LANG_EXPR_DEPTH + 2, ')');
  eval(deep.c_str(), &e); CHECK(e == LE_DEEP);           // bounded recursion, no stack blow-up
  std::string ok(LANG_EXPR_DEPTH, '('); ok += "1"; ok += std::string(LANG_EXPR_DEPTH, ')');
  CHECK(eval(ok.c_str(), &e) == "1" && e == 0);
  std::string many; for (int i = 0; i < 50; i++) many += "-"; many += "1";
  eval(many.c_str(), &e); CHECK(e == LE_DEEP);
  // RND stays in range
  { LangStore st = store(); lang_clear(&st); lang_edit(&st, "10 FOR I=1 TO 200"); lang_edit(&st, "20 IF RND(6)>5 THEN 40"); lang_edit(&st, "25 GOTO 50");
    lang_edit(&st, "40 PRINT 99"); lang_edit(&st, "50 NEXT I"); Out o; LangRun r; CHECK(run(st, o, &r) == LR_END); CHECK(o.lines.empty()); }
}

static void test_statements() {
  { LangStore st = store(); Out o; LangRun r;
    load(st, {"10 A=5", "20 LET B=A*2", "30 PRINT A; \" \"; B", "40 PRINT \"x\", A", "50 PRINT", "60 END"});
    CHECK(run(st, o, &r) == LR_END);
    CHECK(o.lines.size() == 3 && o.lines[0] == "5 10" && o.lines[1] == "x 5" && o.lines[2] == ""); }
  { LangStore st = store(); Out o; LangRun r;                                 // GOTO / IF / REM / lowercase
    load(st, {"10 rem hello", "20 a=0", "30 a=a+1", "40 if a<5 then 30", "50 print a", "60 goto 80", "70 print 111", "80 end"});
    CHECK(run(st, o, &r) == LR_END && o.lines.size() == 1 && o.lines[0] == "5"); }
  { LangStore st = store(); Out o; LangRun r;                                 // IF ... GOTO form, false branch falls through
    load(st, {"10 IF 0 GOTO 40", "20 PRINT 1", "30 END", "40 PRINT 2"});
    CHECK(run(st, o, &r) == LR_END && o.text == "1\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // GOSUB / RETURN
    load(st, {"10 GOSUB 100", "20 GOSUB 100", "30 PRINT \"back\"", "40 END", "100 N=N+1", "110 PRINT N", "120 RETURN"});
    CHECK(run(st, o, &r) == LR_END && o.text == "1\n2\nback\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // many sequential calls never exhaust the return stack; nested returns unwind in order
    load(st, {"10 FOR I=1 TO 20", "20 GOSUB 100", "30 NEXT I", "40 PRINT N", "50 GOSUB 200", "60 PRINT \"done\"", "70 END",
              "100 N=N+1", "110 RETURN", "200 PRINT \"a\"", "210 GOSUB 300", "220 PRINT \"c\"", "230 RETURN", "300 PRINT \"b\"", "310 RETURN"});
    CHECK(run(st, o, &r) == LR_END && o.lines.size() == 5 && o.lines[0] == "20" && o.lines[1] == "a" && o.lines[2] == "b" && o.lines[3] == "c" && o.lines[4] == "done"); }
  { LangStore st = store(); Out o; LangRun r;                                 // nested FOR, STEP, negative step
    load(st, {"10 FOR I=1 TO 3", "20 FOR J=I TO 3", "30 S=S+I*J", "40 NEXT J", "50 NEXT I", "60 PRINT S",
              "70 FOR K=10 TO 1 STEP -4", "80 PRINT K", "90 NEXT K"});
    CHECK(run(st, o, &r) == LR_END && o.text == "25\n10\n6\n2\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // a loop with an empty range never runs
    load(st, {"10 FOR I=5 TO 1", "20 PRINT 7", "30 NEXT I", "40 PRINT 8"});
    CHECK(run(st, o, &r) == LR_END && o.text == "8\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // the empty-range skip finds the RIGHT NEXT with nesting
    load(st, {"10 FOR I=5 TO 1", "20 FOR J=1 TO 2", "30 PRINT 7", "40 NEXT J", "50 NEXT I", "60 PRINT 8"});
    CHECK(run(st, o, &r) == LR_END && o.text == "8\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // loop bounds are evaluated once
    load(st, {"10 N=3", "20 FOR I=1 TO N", "30 N=10", "40 C=C+1", "50 NEXT I", "60 PRINT C"});
    CHECK(run(st, o, &r) == LR_END && o.text == "3\n"); }
  { LangStore st = store(); Out o; LangRun r; uint32_t slept = 0;             // SLEEP is reported, never performed here
    load(st, {"10 SLEEP 250", "20 SLEEP 0", "30 SLEEP 5", "40 PRINT 1"});
    CHECK(run(st, o, &r, 1000, &slept) == LR_END && slept == 255 && o.text == "1\n"); }
  { LangStore st = store(); Out o; LangRun r;
    load(st, {"10 LED R 1", "20 LED G 0", "30 LED g 5", "40 LCD \"hi there\"", "50 LCD 42", "60 LCD -7"});
    CHECK(run(st, o, &r) == LR_END && o.led[0] == 1 && o.led[1] == 1 && o.lcd == "-7"); }
  { LangStore st = store(); Out o; LangRun r;                                 // an LCD string longer than 16 chars is cut
    load(st, {"10 LCD \"0123456789ABCDEFGHIJ\""});
    CHECK(run(st, o, &r) == LR_END && o.lcd == "0123456789ABCDEF"); }
  { LangStore st = store(); Out o; LangRun r;                                 // fib
    load(st, {"10 A=0", "20 B=1", "30 FOR I=1 TO 10", "40 PRINT A", "50 T=A+B", "60 A=B", "70 B=T", "80 NEXT I"});
    CHECK(run(st, o, &r) == LR_END && o.text == "0\n1\n1\n2\n3\n5\n8\n13\n21\n34\n"); }
  { LangStore st = store(); Out o; LangRun r;                                 // primes up to 30 by trial division
    load(st, {"10 FOR N=2 TO 30", "20 P=1", "30 D=2", "40 IF D*D>N THEN 80", "50 IF N%D=0 THEN P=0", "55 GOTO 70", "60 REM", "70 D=D+1", "75 GOTO 40", "80 IF P THEN 90", "85 GOTO 95", "90 PRINT N", "95 NEXT N"});
    // line 50 uses the unsupported "THEN P=0" form: the program must stop with a syntax error, not misbehave
    CHECK(run(st, o, &r) == LR_ERROR && r.err == LE_SYNTAX && r.cur_line == 50); }
  { LangStore st = store(); Out o; LangRun r;
    load(st, {"10 FOR N=2 TO 30", "20 P=1", "30 D=2", "40 IF D*D>N THEN 90", "50 IF N%D<>0 THEN 70", "60 P=0", "65 GOTO 90", "70 D=D+1", "80 GOTO 40", "90 IF P=0 THEN 110", "100 PRINT N", "110 NEXT N"});
    CHECK(run(st, o, &r) == LR_END);
    CHECK(o.text == "2\n3\n5\n7\n11\n13\n17\n19\n23\n29\n"); }
}

static void test_errors() {
  struct Case { std::initializer_list<const char*> prog; uint8_t err; uint16_t line; };
  Case cases[] = {
    { {"10 GOTO 99"}, LE_NOLINE, 10 },
    { {"10 GOSUB 99"}, LE_NOLINE, 10 },
    { {"10 RETURN"}, LE_RETURN, 10 },
    { {"10 NEXT"}, LE_NEXT, 10 },
    { {"10 NEXT I"}, LE_NEXT, 10 },
    { {"10 FOR I=5 TO 1"}, LE_NEXT, 10 },                          // empty range and no NEXT anywhere
    { {"10 FOR I=1 TO 3 STEP 0", "20 NEXT I"}, LE_RANGE, 10 },
    { {"10 FOR 1=1 TO 3"}, LE_SYNTAX, 10 },
    { {"10 PRINT \"abc"}, LE_SYNTAX, 10 },
    { {"10 PRINT 1 +"}, LE_SYNTAX, 10 },
    { {"10 FROB"}, LE_SYNTAX, 10 },
    { {"10 A=1/0"}, LE_DIV0, 10 },
    { {"10 SLEEP -1"}, LE_RANGE, 10 },
    { {"10 LED X 1"}, LE_SYNTAX, 10 },
    { {"10 GOTO 20 30", "20 END"}, LE_SYNTAX, 10 },
    { {"10 END 5"}, LE_SYNTAX, 10 },
    { {"10 A=1", "20 B=A/(A-1)"}, LE_DIV0, 20 },
  };
  for (auto& c : cases) {
    LangStore st = store(); Out o; LangRun r; lang_clear(&st);
    for (const char* l : c.prog) lang_edit(&st, l);
    uint8_t k = run(st, o, &r);
    CHECK(k == LR_ERROR && r.err == c.err && r.cur_line == c.line);
  }
  { // a FOR without NEXT simply runs once and the program ends (BASIC dialects differ; this one is documented)
    LangStore st = store(); Out o; LangRun r; load(st, {"10 FOR I=1 TO 3", "20 PRINT I"});
    CHECK(run(st, o, &r) == LR_END && o.text == "1\n");
  }
  { // GOSUB depth
    LangStore st = store(); Out o; LangRun r; load(st, {"10 GOSUB 10"});
    CHECK(run(st, o, &r) == LR_ERROR && r.err == LE_GOSUB_FULL);
  }
  { // FOR depth: five different loop variables
    LangStore st = store(); Out o; LangRun r; load(st, {"10 FOR A=1 TO 2", "20 FOR B=1 TO 2", "30 FOR C=1 TO 2", "40 FOR D=1 TO 2", "50 FOR E=1 TO 2"});
    CHECK(run(st, o, &r) == LR_ERROR && r.err == LE_FOR_FULL);
  }
  { // runaway program: the host test caps the steps; the interpreter itself never blocks
    LangStore st = store(); Out o; LangRun r; load(st, {"10 GOTO 10"});
    CHECK(run(st, o, &r, 5000) == LR_RUN);
  }
  { // running off the end is a normal end
    LangStore st = store(); Out o; LangRun r; load(st, {"10 PRINT 1"});
    CHECK(run(st, o, &r) == LR_END);
    lang_clear(&st); CHECK(run(st, o, &r) == LR_END);                 // empty program
  }
  { char m[32]; CHECK(lang_error_text(LE_DIV0, m) == 8 && !strcmp(m, "DIV BY 0")); CHECK(lang_error_text(200, m) > 0); }
}

static void test_store() {
  LangStore st = store(100);
  char t[80];
  CHECK(lang_line_count(&st) == 0 && lang_used(&st) == 1);            // erased EEPROM (0xFF) reads as an empty program
  CHECK(lang_edit(&st, "20 B") == LS_OK && lang_edit(&st, "10 A") == LS_OK && lang_edit(&st, "30 C") == LS_OK);
  CHECK(lang_line_count(&st) == 3);
  CHECK(lang_get(&st, 0, t) == 10 && !strcmp(t, "A"));                // kept sorted by number
  CHECK(lang_get(&st, 1, t) == 20 && lang_get(&st, 2, t) == 30 && lang_get(&st, 3, t) == 0);
  CHECK(lang_edit(&st, "20 BBBB") == LS_OK && lang_line_count(&st) == 3);   // replace (longer)
  CHECK(lang_get(&st, 1, t) == 20 && !strcmp(t, "BBBB") && lang_get(&st, 2, t) == 30 && !strcmp(t, "C"));
  CHECK(lang_edit(&st, "20 X") == LS_OK);                              // replace (shorter)
  CHECK(lang_get(&st, 1, t) == 20 && !strcmp(t, "X") && lang_get(&st, 2, t) == 30 && !strcmp(t, "C"));
  CHECK(lang_edit(&st, "20") == LS_OK && lang_line_count(&st) == 2);   // delete
  CHECK(lang_get(&st, 1, t) == 30);
  CHECK(lang_edit(&st, "99") == LS_OK && lang_line_count(&st) == 2);   // deleting a missing line is a no-op
  CHECK(lang_edit(&st, "  40   print  1  ") == LS_OK && lang_get(&st, 2, t) == 40 && !strcmp(t, "print  1"));   // trimmed, inner spacing kept
  CHECK(lang_edit(&st, "abc") == LS_BADLINE && lang_edit(&st, "0 x") == LS_BADLINE && lang_edit(&st, "70000 x") == LS_BADLINE && lang_edit(&st, "") == LS_BADLINE);
  std::string longt = "10 " + std::string(LANG_LINE_MAX + 1, 'x');
  CHECK(lang_edit(&st, longt.c_str()) == LS_TOOLONG);
  // capacity: fill until FULL, a failed edit changes nothing
  lang_clear(&st);
  int n = 0; while (n < 100 && lang_edit(&st, ("1" + std::to_string(1000 + n) + " PRINT 1").c_str()) == LS_OK) n++;
  CHECK(n > 5 && n < 100 && lang_used(&st) <= 100);
  uint16_t cnt = lang_line_count(&st), used = lang_used(&st);
  std::vector<uint8_t> snap = ram;
  CHECK(lang_edit(&st, "5 PRINT 123456") == LS_FULL);
  CHECK(lang_line_count(&st) == cnt && lang_used(&st) == used && snap == ram);
  CHECK(lang_edit(&st, "10") == LS_OK);                                // deleting a missing line again: still fine
  // a corrupt store never makes the reader run away
  ram.assign(100, 0x7F); LangStore bad{100, s_rd, s_wr};
  CHECK(lang_line_count(&bad) == 0);
  ram.assign(100, 0); CHECK(lang_line_count(&bad) == 0);
  // model test against a sorted vector
  LangStore m = store(300);
  std::vector<std::pair<int, std::string>> model;
  srand(3);
  for (int i = 0; i < 4000; i++) {
    int num = 1 + rand() % 12;
    bool del = rand() % 4 == 0;
    std::string text = del ? "" : std::string("PRINT ") + std::to_string(rand() % 1000);
    std::string raw = std::to_string(num) + " " + text;
    int8_t r = lang_edit(&m, raw.c_str());
    if (r == LS_OK) {
      size_t k = 0; while (k < model.size() && model[k].first < num) k++;
      bool have = k < model.size() && model[k].first == num;
      if (del) { if (have) model.erase(model.begin() + (long)k); }
      else if (have) model[k].second = text; else model.insert(model.begin() + (long)k, {num, text});
    } else CHECK(r == LS_FULL);
    if (i % 50 == 0) {
      CHECK(lang_line_count(&m) == model.size());
      for (size_t k = 0; k < model.size(); k++) { char tt[80]; CHECK(lang_get(&m, (uint16_t)k, tt) == model[k].first && model[k].second == tt); }
    }
  }
}

static void test_identical_edit() {
  LangStore st = store(200);
  lang_edit(&st, "10 A"); lang_edit(&st, "20 B");
  std::vector<uint8_t> before = ram;
  lang_edit(&st, "20 B");                                              // identical replacement changes no byte
  CHECK(before == ram);
}

int main() {
  test_expressions(); test_statements(); test_errors(); test_store(); test_identical_edit();
  std::printf("lang: %d checks, %d failed\n", total, fails);
  return fails ? 1 : 0;
}
