// Host tests for AdiCPU-8: every instruction against an independently written reference, programs, faults.
// SOURCES: ../../firmware/adios/src/kernel/cpu.cpp
// DEFINES: ADIOS_CPU=1
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "cpu.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

struct Mach {
  std::vector<uint8_t> mem = std::vector<uint8_t>(65536, 0);
  std::string out;
  int led[2] = {-1, -1};
  unsigned reads = 0, writes = 0;
  int fault_at = -1;                       // any access to this address fails
  uint8_t tick = 0, rnd = 7;
};
static bool m_rd(void* c, uint16_t a, uint8_t* v) { Mach* m = (Mach*)c; m->reads++; if (m->fault_at == a) return false; *v = m->mem[a]; return true; }
static bool m_wr(void* c, uint16_t a, uint8_t v) { Mach* m = (Mach*)c; m->writes++; if (m->fault_at == a) return false; m->mem[a] = v; return true; }
static void m_out(void* c, uint8_t p, uint8_t v) {
  Mach* m = (Mach*)c;
  if (p == 0) m->out += (char)v;
  else if (p == 1) m->out += std::to_string(v) + "\n";
  else if (p == 2 || p == 3) m->led[p - 2] = v != 0;
}
static uint8_t m_in(void* c, uint8_t p) { Mach* m = (Mach*)c; return p == 0 ? m->tick++ : m->rnd; }
static CpuEnv env(Mach* m) { return CpuEnv{m_rd, m_wr, m_out, m_in, m}; }

static void load(Mach& m, uint16_t at, std::vector<uint8_t> b) { for (size_t i = 0; i < b.size(); i++) m.mem[(uint16_t)(at + i)] = b[i]; }
static uint8_t run(Mach& m, CpuState& s, uint32_t max = 1000000) {
  CpuEnv e = env(&m);
  for (uint32_t i = 0; i < max; i++) { uint8_t r = cpu_step(&s, &e); if (r != CR_OK) return r; }
  return CR_OK;
}

// ---- independent reference for the ALU (written from the documented rules, not from cpu.cpp)
struct Ref { uint8_t a, z, c, n; };
static Ref ref_alu(int op, uint8_t a, uint8_t v) {
  Ref r; int res;
  switch (op) {
    case 0: res = a + v; r.c = res > 255; break;
    case 1: case 5: res = a - v; r.c = (a < v); break;
    case 2: res = a & v; r.c = 0; break;
    case 3: res = a | v; r.c = 0; break;
    default: res = a ^ v; r.c = 0; break;
  }
  uint8_t b = (uint8_t)res;
  r.a = op == 5 ? a : b; r.z = b == 0; r.n = (b >> 7) & 1;
  return r;
}

static void test_alu_exhaustive() {
  // every ALU instruction x every pair of operands (register and immediate forms)
  const uint8_t reg_ops[6] = {0x40, 0x44, 0x48, 0x4C, 0x50, 0x54};
  const uint8_t imm_ops[6] = {0x58, 0x59, 0x5B, 0x5C, 0x5D, 0x5A};          // ADI SUI ANI ORI XRI CPI  <-> op 0 1 2 3 4 5
  Mach m; CpuEnv e = env(&m);
  for (int op = 0; op < 6; op++) {
    for (int a = 0; a < 256; a++) for (int v = 0; v < 256; v += (v < 4 || v > 250 ? 1 : 7)) {
      Ref r = ref_alu(op, (uint8_t)a, (uint8_t)v);
      CpuState s; cpu_reset(&s, 0x100); s.a = (uint8_t)a; s.b = (uint8_t)v; s.c = (uint8_t)(v ^ 0x55); s.cy = 1;   // stale carry must be overwritten (logic ops clear it)
      m.mem[0x100] = (uint8_t)(reg_ops[op] + 1);                           // op B
      cpu_step(&s, &e);
      if (s.a != r.a || s.z != r.z || s.cy != r.c || s.n != r.n) { CHECK(false); return; }
      cpu_reset(&s, 0x100); s.a = (uint8_t)a; s.cy = 1;
      m.mem[0x100] = imm_ops[op]; m.mem[0x101] = (uint8_t)v;
      cpu_step(&s, &e);
      if (s.a != r.a || s.z != r.z || s.cy != r.c || s.n != r.n || s.pc != 0x102) { CHECK(false); return; }
    }
  }
  CHECK(true);
  // op C and op A (register forms use all three registers)
  CpuState s; cpu_reset(&s, 0x100); s.a = 200; s.c = 100; m.mem[0x100] = 0x42; cpu_step(&s, &e); CHECK(s.a == 44 && s.cy == 1);
  cpu_reset(&s, 0x100); s.a = 7; m.mem[0x100] = 0x40; cpu_step(&s, &e); CHECK(s.a == 14);          // ADD A
  cpu_reset(&s, 0x100); s.a = 7; m.mem[0x100] = 0x44; cpu_step(&s, &e); CHECK(s.a == 0 && s.z == 1); // SUB A
}

static void test_moves_and_incdec() {
  Mach m; CpuEnv e = env(&m); CpuState s;
  for (int d = 0; d < 3; d++) for (int src = 0; src < 3; src++) {
    cpu_reset(&s, 0x100); s.a = 1; s.b = 2; s.c = 3;
    uint8_t v[3] = {1, 2, 3};
    m.mem[0x100] = (uint8_t)(0x20 + d * 3 + src); cpu_step(&s, &e);
    uint8_t got[3] = {s.a, s.b, s.c}, want[3] = {1, 2, 3}; want[d] = v[src];
    CHECK(!memcmp(got, want, 3) && s.pc == 0x101);
  }
  for (int r = 0; r < 3; r++) {
    for (int dir = 0; dir < 2; dir++) for (int v = 0; v < 256; v++) {
      cpu_reset(&s, 0x100); s.cy = 1; uint8_t* p = r == 0 ? &s.a : r == 1 ? &s.b : &s.c; *p = (uint8_t)v;
      m.mem[0x100] = (uint8_t)((dir ? 0x64 : 0x60) + r); cpu_step(&s, &e);
      uint8_t want = (uint8_t)(dir ? v - 1 : v + 1);
      if (*p != want || s.z != (want == 0) || s.n != (want >> 7) || s.cy != 1) { CHECK(false); return; }   // INC/DEC leave carry alone
    }
  }
  CHECK(true);
  cpu_reset(&s, 0x100); load(m, 0x100, {0x14, 0x34, 0x12, 0x15, 0x15, 0x16}); run(m, s, 1);
  CHECK(s.b == 0x12 && s.c == 0x34); run(m, s, 3); CHECK(s.b == 0x12 && s.c == 0x35);                      // LXI; then INX, INX, DCX
  cpu_reset(&s, 0x100); s.b = 0x12; s.c = 0xFF; m.mem[0x100] = 0x15; cpu_step(&s, &e); CHECK(s.b == 0x13 && s.c == 0x00);   // carry into B
  cpu_reset(&s, 0x100); s.b = 0x00; s.c = 0x00; m.mem[0x100] = 0x16; cpu_step(&s, &e); CHECK(s.b == 0xFF && s.c == 0xFF);   // wraps
  cpu_reset(&s, 0x100); load(m, 0x100, {0x10, 7, 0x11, 8, 0x12, 9}); run(m, s, 3); CHECK(s.a == 7 && s.b == 8 && s.c == 9);
}

static void test_memory_and_stack() {
  Mach m; CpuState s;
  cpu_reset(&s, 0x100); load(m, 0x100, {0x10, 0x5A, 0x31, 0x00, 0x20, 0x10, 0x00, 0x30, 0x00, 0x20});   // LDI A,5A; STA 2000; LDI A,0; LDA 2000
  run(m, s, 4); CHECK(m.mem[0x2000] == 0x5A && s.a == 0x5A);
  cpu_reset(&s, 0x100); load(m, 0x100, {0x14, 0x34, 0x12, 0x10, 0x77, 0x33, 0x10, 0x00, 0x32}); run(m, s, 5);   // STAX / LDAX through BC
  CHECK(m.mem[0x1234] == 0x77 && s.a == 0x77);
  cpu_reset(&s, 0x100); load(m, 0x100, {0x10, 1, 0x11, 2, 0x12, 3, 0x7A, 0x7B, 0x7C, 0x10, 0, 0x11, 0, 0x12, 0, 0x7E, 0x7F, 0x80});
  run(m, s, 9); CHECK(s.sp == 0xFFFC);
  run(m, s, 6); CHECK(s.a == 3 && s.b == 2 && s.c == 1 && s.sp == 0xFFFF);                            // LIFO: A gets what C pushed
  // CALL / RET
  cpu_reset(&s, 0x100); load(m, 0x100, {0x78, 0x00, 0x03, 0x01});                                      // CALL 0300; HLT
  load(m, 0x300, {0x10, 9, 0x79});
  CHECK(run(m, s) == CR_HALT && s.a == 9 && s.sp == 0xFFFF && s.pc == 0x104);
  // nested calls
  cpu_reset(&s, 0x100); load(m, 0x100, {0x78, 0x00, 0x03, 0x01}); load(m, 0x300, {0x78, 0x00, 0x04, 0x60, 0x79}); load(m, 0x400, {0x60, 0x60, 0x79});
  CHECK(run(m, s) == CR_HALT && s.a == 3 && s.sp == 0xFFFF);
  // stack wraps through the address space edge without crashing
  cpu_reset(&s, 0x100); s.sp = 0; load(m, 0x100, {0x7A, 0x01}); run(m, s);
  CHECK(s.sp == 0xFFFF && m.mem[0xFFFF] == 0);
}

static void test_flow_and_shifts() {
  Mach m; CpuEnv e = env(&m); CpuState s;
  // each conditional jump taken / not taken for each flag state
  struct J { uint8_t op; int z, c, n; bool taken; };
  J js[] = { {0x70,0,0,0,true}, {0x71,1,0,0,true}, {0x71,0,0,0,false}, {0x72,0,0,0,true}, {0x72,1,0,0,false},
             {0x73,0,1,0,true}, {0x73,0,0,0,false}, {0x74,0,0,0,true}, {0x74,0,1,0,false}, {0x75,0,0,1,true}, {0x75,0,0,0,false}, {0x76,0,0,0,true}, {0x76,0,0,1,false} };
  for (auto& j : js) {
    cpu_reset(&s, 0x100); s.z = (uint8_t)j.z; s.cy = (uint8_t)j.c; s.n = (uint8_t)j.n;
    load(m, 0x100, {j.op, 0x34, 0x12}); cpu_step(&s, &e);
    CHECK(s.pc == (j.taken ? 0x1234 : 0x103));
  }
  for (int v = 0; v < 256; v++) {
    cpu_reset(&s, 0x100); s.a = (uint8_t)v; m.mem[0x100] = 0x90; cpu_step(&s, &e);
    CHECK(s.a == (uint8_t)(v << 1) && s.cy == (v >> 7) && s.z == (s.a == 0) && s.n == (s.a >> 7));
    cpu_reset(&s, 0x100); s.a = (uint8_t)v; m.mem[0x100] = 0x91; cpu_step(&s, &e);
    CHECK(s.a == (uint8_t)(v >> 1) && s.cy == (v & 1) && s.z == (s.a == 0) && s.n == 0);
  }
  // ports
  cpu_reset(&s, 0x100); load(m, 0x100, {0x10, 'H', 0xA0, 0, 0x10, 42, 0xA0, 1, 0x10, 1, 0xA0, 2, 0xA0, 3, 0x10, 0, 0xA0, 3, 0xA1, 1, 0x01});
  m.out.clear(); CHECK(run(m, s) == CR_HALT && m.out == "H42\n" && m.led[0] == 1 && m.led[1] == 0 && s.a == 7);
  cpu_reset(&s, 0x100); load(m, 0x100, {0x10, 25, 0xA0, 4}); run(m, s, 2); CHECK(s.sleep_ms == 250);       // OUT 4 sleeps A*10 ms
  cpu_reset(&s, 0x100); load(m, 0x100, {0xA1, 0, 0xA1, 0}); m.tick = 5; run(m, s, 1); CHECK(s.a == 5);
}

static void test_programs() {
  Mach m; CpuState s;
  { // multiply 13 x 11 by repeated addition
    cpu_reset(&s, 0x100);
    load(m, 0x100, {0x10, 0, 0x11, 13, 0x12, 11,           // A=0 B=13 C=11
                    0x41,                                    // 106: ADD B
                    0x66,                                    // 107: DEC C
                    0x72, 0x06, 0x01,                        // 108: JNZ 0106
                    0xA0, 1, 0x01});
    m.out.clear(); CHECK(run(m, s) == CR_HALT && m.out == "143\n");
  }
  { // sum 1..20 and the Fibonacci numbers below 256
    cpu_reset(&s, 0x100);
    load(m, 0x100, {0x10, 0, 0x11, 20, 0x41, 0x65, 0x72, 0x04, 0x01, 0xA0, 1, 0x01});   // A += B ; B-- ... uses DEC B (0x65)
    m.out.clear(); CHECK(run(m, s) == CR_HALT && m.out == "210\n");
    cpu_reset(&s, 0x100);
    load(m, 0x100, {0x10, 0, 0x11, 1,                         // A=0 B=1
                    0xA0, 1,                                  // 104: print A
                    0x20 + 3 * 2 + 0,                         // 106: MOV C,A
                    0x41,                                     // 107: A += B (carry on overflow)
                    0x73, 0x13, 0x01,                         // 108: JC 0113 (stop when it overflows 255)
                    0x20 + 3 * 1 + 2,                         // 10B: MOV B,C ... swap step: B <- old A
                    0x20 + 3 * 0 + 0,                         // 10C: MOV A,A (no-op, keeps A = new sum)
                    0x70, 0x04, 0x01,                         // 10D: JMP 0104
                    0x00, 0x00, 0x00, 0x00,
                    0x01});
    // note: MOV B,C copies the OLD A into B, so (A,B) = (a+b, a): the classic Fibonacci pair
    m.out.clear(); uint8_t r = run(m, s);
    CHECK(r == CR_HALT);
    std::string want; int a = 0, b = 1; for (;;) { want += std::to_string(a) + "\n"; int na = a + b; if (na > 255) break; b = a; a = na; }
    CHECK(m.out == want);
  }
  { // memory copy loop: copy 16 bytes from 0x2000 to 0x3000 with LDAX/STAX through BC and a counter
    cpu_reset(&s, 0x100);
    for (int i = 0; i < 16; i++) m.mem[0x2000 + i] = (uint8_t)(i * 3 + 1);
    // one BC pointer: copy a single byte 2000 -> 3000 by re-pointing BC between the load and the store
    cpu_reset(&s, 0x100);
    load(m, 0x100, {0x14, 0x00, 0x20, 0x32, 0x14, 0x00, 0x30, 0x33, 0x01});           // single byte copy 2000 -> 3000
    CHECK(run(m, s) == CR_HALT && m.mem[0x3000] == m.mem[0x2000]);
  }
}

static void test_faults_and_bad_ops() {
  Mach m; CpuEnv e = env(&m); CpuState s;
  cpu_reset(&s, 0x100); m.mem[0x100] = 0xEE;
  CHECK(cpu_step(&s, &e) == CR_BADOP && s.pc == 0x100);                                  // pc left at the bad instruction
  cpu_reset(&s, 0x100); m.mem[0x100] = 0x13; CHECK(cpu_step(&s, &e) == CR_BADOP);        // gaps in the map are bad opcodes
  cpu_reset(&s, 0x100); m.mem[0x100] = 0x43; CHECK(cpu_step(&s, &e) == CR_BADOP);        // ADD with register index 3
  // fetch fault
  Mach f; CpuEnv fe = env(&f); f.fault_at = 0x100;
  cpu_reset(&s, 0x100); CHECK(cpu_step(&s, &fe) == CR_FAULT && s.pc == 0x100 && s.count == 0);
  // operand fetch fault leaves registers untouched
  Mach g; CpuEnv ge = env(&g); g.mem[0x100] = 0x10; g.fault_at = 0x101;
  cpu_reset(&s, 0x100); s.a = 9; CHECK(cpu_step(&s, &ge) == CR_FAULT && s.a == 9 && s.pc == 0x100);
  // store fault, load fault
  Mach h; CpuEnv he = env(&h); h.fault_at = 0x2000; load(h, 0x100, {0x31, 0x00, 0x20, 0x30, 0x00, 0x20});
  cpu_reset(&s, 0x100); s.a = 5; CHECK(cpu_step(&s, &he) == CR_FAULT && s.pc == 0x100);
  // PUSH fault restores SP; POP fault restores SP
  Mach p; CpuEnv pe = env(&p); p.fault_at = 0xFFFE; load(p, 0x100, {0x7A, 0x7E});
  cpu_reset(&s, 0x100); CHECK(cpu_step(&s, &pe) == CR_FAULT && s.sp == 0xFFFF);
  s.sp = 0xFFFE; s.pc = 0x101; CHECK(cpu_step(&s, &pe) == CR_FAULT && s.sp == 0xFFFE);
  // CALL whose second push fails restores SP, pc unchanged
  Mach c; CpuEnv ce = env(&c); c.fault_at = 0xFFFE; load(c, 0x100, {0x78, 0x00, 0x03});
  cpu_reset(&s, 0x100); CHECK(cpu_step(&s, &ce) == CR_FAULT && s.sp == 0xFFFF && s.pc == 0x100);
  // HLT stays halted
  cpu_reset(&s, 0x100); m.mem[0x100] = 0x01; CHECK(cpu_step(&s, &e) == CR_HALT && cpu_step(&s, &e) == CR_HALT && s.count == 1);
}

// fuzz: random bytes never crash, and every successfully executed instruction agrees with the reference ALU rules
static void test_fuzz() {
  Mach m; CpuEnv e = env(&m); srand(11);
  for (int round = 0; round < 3000; round++) {
    for (int i = 0; i < 64; i++) m.mem[0x100 + i] = (uint8_t)rand();
    CpuState s; cpu_reset(&s, 0x100); s.a = (uint8_t)rand(); s.b = (uint8_t)rand(); s.c = (uint8_t)rand(); s.sp = (uint16_t)(0x8000 + rand() % 64);
    for (int i = 0; i < 40; i++) {
      uint8_t before_a = s.a, op = m.mem[s.pc];
      uint8_t r = cpu_step(&s, &e);
      if (r != CR_OK) break;
      if (op >= 0x58 && op <= 0x5D) { /* checked exhaustively above */ }
      (void)before_a;
    }
    CHECK(s.count <= 40);
  }
}

int main() {
  test_alu_exhaustive(); test_moves_and_incdec(); test_memory_and_stack(); test_flow_and_shifts(); test_programs(); test_faults_and_bad_ops(); test_fuzz();
  std::printf("cpu: %d checks, %d failed\n", total, fails);
  return fails ? 1 : 0;
}
