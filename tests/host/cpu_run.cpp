// Tiny driver: loads a binary image at an address, runs the CPU to HLT (or a step cap), prints the output ports.
// SOURCES: ../../firmware/adios/src/kernel/cpu.cpp
// DEFINES: ADIOS_CPU=1
// (not a test by itself: tests/host/test_asm.py builds and runs it)
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "cpu.h"
static std::vector<uint8_t> mem(65536, 0);
static bool rd(void*, uint16_t a, uint8_t* v) { *v = mem[a]; return true; }
static bool wr(void*, uint16_t a, uint8_t v) { mem[a] = v; return true; }
static void out(void*, uint8_t p, uint8_t v) { if (p == 0) std::putchar(v); else if (p == 1) std::printf("%u\n", v); else if (p == 2 || p == 3) std::printf("[led%u=%u]", p, v); }
static uint8_t in(void*, uint8_t) { return 0; }
int main(int argc, char** argv) {
  if (argc < 3) return 2;
  unsigned org = (unsigned)strtoul(argv[2], 0, 0);
  FILE* f = std::fopen(argv[1], "rb"); if (!f) return 2;
  int c; unsigned a = org; while ((c = std::fgetc(f)) != EOF) mem[(uint16_t)a++] = (uint8_t)c;
  std::fclose(f);
  CpuState s; cpu_reset(&s, (uint16_t)org);
  CpuEnv e = { rd, wr, out, in, 0 };
  uint8_t r = CR_OK;
  for (unsigned i = 0; i < 2000000 && r == CR_OK; i++) r = cpu_step(&s, &e);
  std::printf("[end %u after %u instructions]\n", r, (unsigned)s.count);
  return r == CR_HALT ? 0 : 1;
}
