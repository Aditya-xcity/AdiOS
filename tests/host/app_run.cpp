// Host driver for AdiCPU-8 APPLICATIONS (games): the reference implementation of the application ports described in
// docs/GRAPHICS.md, running the same cpu.cpp that runs on the Arduino. Not a test by itself: tests/host/test_apps.py builds and drives it.
//
//   app_run IMAGE.bin ORG --time MS [--keys T:HEX,T:HEX..] [--peek ADDR:LEN ..] [--seed N]
//
// Virtual time: every instruction costs 120 us (about the 8.4k instructions/s measured on the board); OUT 4 sleeps A x 10 ms.
// Output (one item per line): FRAME <64 hex digits: the 32 LCD cells row-major>, FLUSHES n, GLYPH slot hex16, TONES n LAST p,
// LED2/LED3 value, END code ms steps, PEEK addr hex, PRINT text.
// SOURCES: ../../firmware/adios/src/kernel/cpu.cpp
// DEFINES: ADIOS_CPU=1
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "cpu.h"

static std::vector<uint8_t> mem(65536, 0);

struct Key { uint32_t t; uint8_t code; };
struct App {
  uint8_t frame[32];
  uint8_t cursor = 0;
  uint32_t flushes = 0, tones = 0; uint8_t last_tone = 0;
  uint8_t glyph[8][8]; int gslot = -1, gpos = 0; uint32_t glyph_defs = 0;
  std::vector<Key> keys; size_t next_key = 0; std::vector<uint8_t> queue;
  uint64_t us = 0; uint32_t seed = 1;
  uint8_t led[2] = {0, 0};
  std::string print;
  uint8_t shown[32];
  App() { memset(frame, ' ', 32); memset(shown, 0, 32); memset(glyph, 0, sizeof(glyph)); }
};

static bool rd(void*, uint16_t a, uint8_t* v) { *v = mem[a]; return true; }
static bool wr(void*, uint16_t a, uint8_t v) { mem[a] = v; return true; }

static void out(void* c, uint8_t p, uint8_t v) {
  App* a = (App*)c;
  switch (p) {
    case 0: if (v >= 32 && v < 127) a->print += (char)v; else if (v == 10) a->print += '\n'; break;
    case 1: a->print += std::to_string(v) + "\n"; break;
    case 2: case 3: a->led[p - 2] = v ? 1 : 0; break;
    case 4: a->us += (uint64_t)v * 10000; break;
    case 5: if (v < 32) a->cursor = v; break;
    case 6: a->frame[a->cursor] = v; a->cursor = (uint8_t)((a->cursor + 1) & 31); break;
    case 7: a->flushes++; memcpy(a->shown, a->frame, 32); break;
    case 8:
      if (v & 0x80) { a->gslot = v & 7; a->gpos = 0; }
      else if (a->gslot >= 0) { a->glyph[a->gslot][a->gpos++] = v & 0x1F; if (a->gpos == 8) { a->gslot = -1; a->glyph_defs++; } }
      break;
    case 9: a->tones++; a->last_tone = v; break;
    case 10: memset(a->frame, ' ', 32); a->cursor = 0; break;
  }
}

static uint8_t in(void* c, uint8_t p) {
  App* a = (App*)c;
  switch (p) {
    case 0: return (uint8_t)((a->us / 1000) >> 2);                       // 4 ms ticks, wrapping like the firmware
    case 1: a->seed ^= a->seed << 13; a->seed ^= a->seed >> 17; a->seed ^= a->seed << 5; return (uint8_t)a->seed;
    case 2:                                                              // next key, 0 if none
      while (a->next_key < a->keys.size() && a->keys[a->next_key].t <= a->us / 1000) { if (a->queue.size() < 8) a->queue.push_back(a->keys[a->next_key].code); a->next_key++; }
      if (a->queue.empty()) return 0;
      { uint8_t k = a->queue.front(); a->queue.erase(a->queue.begin()); return k; }
  }
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  App app; uint32_t limit_ms = 1000; std::vector<std::pair<unsigned, unsigned>> peeks;
  unsigned org = (unsigned)strtoul(argv[2], 0, 0);
  FILE* f = std::fopen(argv[1], "rb"); if (!f) return 2;
  int ch; unsigned ad = org; while ((ch = std::fgetc(f)) != EOF) mem[(uint16_t)ad++] = (uint8_t)ch;
  std::fclose(f);
  for (int i = 3; i < argc; i++) {
    std::string s = argv[i];
    if (s == "--time" && i + 1 < argc) limit_ms = (uint32_t)atoi(argv[++i]);
    else if (s == "--seed" && i + 1 < argc) app.seed = (uint32_t)atoi(argv[++i]) | 1;
    else if (s == "--peek" && i + 1 < argc) { unsigned a, l; sscanf(argv[++i], "%x:%u", &a, &l); peeks.push_back({a, l}); }
    else if (s == "--keys" && i + 1 < argc) {
      std::string k = argv[++i]; size_t p = 0;
      while (p < k.size()) { size_t e = k.find(',', p); if (e == std::string::npos) e = k.size(); std::string it = k.substr(p, e - p); size_t c = it.find(':'); if (c != std::string::npos) app.keys.push_back({(uint32_t)atoi(it.substr(0, c).c_str()), (uint8_t)strtoul(it.substr(c + 1).c_str(), 0, 16)}); p = e + 1; }
    }
  }
  CpuState s; cpu_reset(&s, (uint16_t)org);
  CpuEnv e = { rd, wr, out, in, &app };
  uint8_t r = CR_OK; uint64_t steps = 0;
  while (r == CR_OK && app.us / 1000 < limit_ms) { r = cpu_step(&s, &e); app.us += 120; steps++; if (steps > 50000000ULL) break; }
  std::printf("FRAME "); for (int i = 0; i < 32; i++) std::printf("%02x", app.shown[i]); std::printf("\n");
  std::printf("FLUSHES %u\nTONES %u LAST %u\nLED2 %u\nLED3 %u\n", app.flushes, app.tones, app.last_tone, app.led[0], app.led[1]);
  for (int g = 0; g < 8; g++) { std::printf("GLYPH %d ", g); for (int i = 0; i < 8; i++) std::printf("%02x", app.glyph[g][i]); std::printf("\n"); }
  for (auto& p : peeks) { std::printf("PEEK %x ", p.first); for (unsigned i = 0; i < p.second; i++) std::printf("%02x", mem[(uint16_t)(p.first + i)]); std::printf("\n"); }
  if (!app.print.empty()) { std::string q = app.print; for (auto& ch : q) if (ch == 10) ch = 32; std::printf("PRINT %s\n", q.c_str()); }
  std::printf("END %u %llu %llu\n", r, (unsigned long long)(app.us / 1000), (unsigned long long)steps);
  return 0;
}
