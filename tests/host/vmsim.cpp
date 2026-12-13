// Page-cache simulation of CPU applications: the REAL vm.cpp + pool.cpp + cpu.cpp, a synthetic backend, application ports counted.
//   vmsim IMAGE.bin ORG FRAMES POLICY(0 fifo,1 lru) FRAMES_TO_RUN
// Prints misses/hits per frame (a frame = one OUT 7). Not a test: used for the phase 10 locality analysis (docs/APPS.md).
// SOURCES: ../../firmware/adios/src/kernel/cpu.cpp ../../firmware/adios/src/kernel/vm.cpp ../../firmware/adios/src/kernel/pool.cpp
// DEFINES: ADIOS_CPU=1 ADIOS_VM=1
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "cpu.h"
#include "vm.h"
#include "pool.h"
static std::vector<uint8_t> store(65536, 0);
static int8_t be_read(void*, uint32_t a, uint8_t* d, uint8_t n) { memcpy(d, &store[a], n); return BE_OK; }
static int8_t be_write(void*, uint32_t a, const uint8_t* d, uint8_t n) { memcpy(&store[a], d, n); return BE_OK; }
static bool rd(void*, uint16_t a, uint8_t* v) { return vm_read(a, v, 1) == VM_OK; }
static bool wr(void*, uint16_t a, uint8_t v) { return vm_write(a, &v, 1) == VM_OK; }
static unsigned flushes; static uint32_t seed = 7;
static std::vector<unsigned> misses_at, instr_at; static uint64_t g_steps;
static void out(void*, uint8_t p, uint8_t) { if (p == 7) { flushes++; VmStats t; vm_stats(&t); misses_at.push_back(t.faults); instr_at.push_back((unsigned)g_steps); } }
static uint8_t in(void*, uint8_t p) { if (p == 1) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (uint8_t)seed; } return 0; }
int main(int argc, char** argv) {
  if (argc < 7) return 2;
  unsigned org = strtoul(argv[2], 0, 0), frames = atoi(argv[3]), pol = atoi(argv[4]), nfr = atoi(argv[5]), keyevery = atoi(argv[6]);
  FILE* f = fopen(argv[1], "rb"); int c; unsigned a = org; while ((c = fgetc(f)) != EOF) store[a++] = (uint8_t)c; fclose(f);
  pool_init();
  VmBackend be = { be_read, be_write, 0 };
  if (vm_init(&be, 65536, (uint8_t)pol, (uint8_t)frames) != VM_OK) { printf("vm_init failed\n"); return 1; }
  CpuState s; cpu_reset(&s, (uint16_t)org); CpuEnv e = { rd, wr, out, in, 0 };
  uint64_t steps = 0; unsigned last = 0; VmStats st0; vm_stats(&st0);
  while (flushes < nfr && steps < 5000000ULL) { if (cpu_step(&s, &e) != CR_OK) break; steps++; g_steps = steps; }
  VmStats st; vm_stats(&st);
  printf("frames %u policy %s: %u flushes, %llu instr (%.0f/frame), misses %u (%.1f/frame), hits %u, hit rate %.1f%%\n", frames, pol ? "LRU" : "FIFO", flushes, (unsigned long long)steps,
         (double)steps / (flushes ? flushes : 1), st.faults, (double)st.faults / (flushes ? flushes : 1), st.hits, 100.0 * st.hits / (st.hits + st.faults));
  printf("  per-frame misses:"); for (size_t i = 1; i < misses_at.size(); i++) printf(" %u", misses_at[i] - misses_at[i - 1]);
  printf("\n  per-frame instr:"); for (size_t i = 1; i < instr_at.size(); i++) printf(" %u", instr_at[i] - instr_at[i - 1]);
  printf("\n");
  return 0;
}
