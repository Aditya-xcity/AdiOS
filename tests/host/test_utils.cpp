// Host-side unit tests for the pure helpers (no Arduino dependencies).
// SOURCES: ../../firmware/adios/src/utils/tokenize.cpp ../../firmware/adios/src/utils/wrap.cpp
#include <cstdio>
#include <cstring>
#include <vector>
#include "tokenize.h"
#include "timeutil.h"
#include "fmt.h"
#include "wrap.h"
#include <string>

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static int tok(const char* in, char** argv, uint8_t* argc, uint8_t max = 8) {
  static char buf[128];
  std::strncpy(buf, in, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  return tokenize_line(buf, argv, max, argc);
}

int main() {
  char* a[8]; uint8_t n;

  CHECK(tok("", a, &n) == TOK_OK && n == 0);
  CHECK(tok("   \t ", a, &n) == TOK_OK && n == 0);
  CHECK(tok("led red on", a, &n) == TOK_OK && n == 3 && !std::strcmp(a[0], "led") && !std::strcmp(a[2], "on"));
  CHECK(tok("  lcd   print  hi  ", a, &n) == TOK_OK && n == 3 && !std::strcmp(a[2], "hi"));
  CHECK(tok("lcd print \"hello  world\"", a, &n) == TOK_OK && n == 3 && !std::strcmp(a[2], "hello  world"));
  CHECK(tok("x \"\" y", a, &n) == TOK_OK && n == 3 && a[1][0] == 0);
  CHECK(tok("lcd print \"oops", a, &n) == TOK_UNTERMINATED);
  CHECK(tok("a b c d e f g h", a, &n) == TOK_OK && n == 8);
  CHECK(tok("a b c d e f g h i", a, &n) == TOK_TOO_MANY && n == 8);
  CHECK(tok("a b c", a, &n, 2) == TOK_TOO_MANY && n == 2);

  uint16_t v = 99;
  CHECK(parse_u16("0", &v) && v == 0);
  CHECK(parse_u16("65535", &v) && v == 65535);
  CHECK(!parse_u16("65536", &v));
  CHECK(!parse_u16("99999999999999", &v));   // must not wrap
  CHECK(!parse_u16("", &v));
  CHECK(!parse_u16("12a", &v));
  CHECK(!parse_u16("-1", &v));
  CHECK(!parse_u16(0, &v));

  // millis() rollover: 32-bit counter wraps at ~49.7 days
  CHECK(!time_elapsed(1000, 900, 200));
  CHECK(time_elapsed(1100, 900, 200));
  CHECK(time_elapsed(100, 0xFFFFFF00u, 300));        // spans the wrap: 356 ms elapsed
  CHECK(!time_elapsed(100, 0xFFFFFF00u, 400));
  CHECK(time_elapsed(0, 0xFFFFFFFFu, 1));
  CHECK(!time_elapsed(0xFFFFFFFFu, 0xFFFFFFFFu, 1));

  char b[16];
  CHECK(!std::strcmp((fmt_u32(b, 0), b), "0"));
  CHECK(!std::strcmp((fmt_u32(b, 4294967295u), b), "4294967295"));
  CHECK(fmt_u32(b, 120) - b == 3);


  // ---- word wrapping: never loses a non-space character, never exceeds the width ----
  {
    auto lines = [](const char* t, uint8_t w) {
      std::vector<std::string> v;
      char d[64];
      uint8_t n = (uint8_t)std::strlen(t);
      for (uint8_t k = 0; wrap_line(t, n, w, k, d); k++) v.push_back(std::string(d, w));
      CHECK(v.size() == wrap_count(t, n, w));
      return v;
    };
    auto squash = [](const std::string& s) { std::string o; for (char c : s) if (c != ' ') o += c; return o; };

    auto v = lines("hello world", 15);
    CHECK(v.size() == 1 && v[0] == "hello world    ");
    v = lines("alpha beta gamma delta", 15);
    CHECK(v.size() == 2 && v[0] == "alpha beta     " && v[1] == "gamma delta    ");
    v = lines("0123456789ABCDEFGHIJ", 15);                    // one long word: hard break, nothing lost
    CHECK(v.size() == 2 && v[0] == "0123456789ABCDE" && v[1] == "FGHIJ          ");
    v = lines("  indented text", 15);                          // first line keeps indentation
    CHECK(v.size() == 1 && v[0] == "  indented text");
    v = lines("exactly15chars!", 15);
    CHECK(v.size() == 1);
    v = lines("123456789012345 next", 15);                     // word fits exactly, then a space
    CHECK(v.size() == 2 && v[0] == "123456789012345" && v[1] == "next           ");
    CHECK(wrap_count("", 0, 15) == 0);
    CHECK(wrap_count("     ", 5, 15) == 1);                    // only spaces: kept on the first line

    // property: for many inputs, joined non-space chars equal the input's non-space chars
    const char* samples[] = {
      "Stack gap : 1111 B free now",
      "MCU sig   : 0CB70C (invalid: read unreliable, chip identity unverified)",
      "  led     led <red|green> <on|off|blink [ms]|heartbeat|auto>",
      "a b c d e f g h i j k l m n o p q r s t u v w x y z",
      "supercalifragilisticexpialidocious and more words here",
      "x                                   y",
    };
    for (const char* t : samples) {
      for (uint8_t w = 1; w <= 20; w++) {
        auto vv = lines(t, w);
        std::string joined, want = squash(t);
        for (auto& l : vv) { CHECK(l.size() == w); joined += squash(l); }
        CHECK(joined == want);
      }
    }
  }

  std::printf("%d/%d host checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
