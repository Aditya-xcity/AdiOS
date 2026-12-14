#include "cpu.h"
#if ADIOS_CPU
#include <string.h>

void cpu_reset(CpuState* s, uint16_t pc) {
  memset(s, 0, sizeof(*s));
  s->pc = pc;
  s->sp = 0xFFFF;
}

struct Ctx { CpuState* s; const CpuEnv* e; };

static bool fetch8(Ctx* x, uint16_t* pc, uint8_t* v) { bool ok = x->e->rd(x->e->ctx, *pc, v); (*pc)++; return ok; }
static bool fetch16(Ctx* x, uint16_t* pc, uint16_t* v) {
  uint8_t lo, hi;
  if (!fetch8(x, pc, &lo) || !fetch8(x, pc, &hi)) return false;
  *v = (uint16_t)(lo | (hi << 8));
  return true;
}

static uint8_t* reg(CpuState* s, uint8_t r) { return r == 0 ? &s->a : r == 1 ? &s->b : &s->c; }
static void zn(CpuState* s, uint8_t v) { s->z = v == 0; s->n = (v & 0x80) != 0; }

// A <- A op v with the flag rules documented in cpu.h. op: 0 ADD 1 SUB 2 AND 3 OR 4 XOR 5 CMP
static void alu(CpuState* s, uint8_t op, uint8_t v) {
  uint16_t r;
  switch (op) {
    case 0: r = (uint16_t)(s->a + v); s->cy = r > 0xFF; break;
    case 1: case 5: r = (uint16_t)(s->a - v); s->cy = s->a < v; break;
    case 2: r = s->a & v; s->cy = 0; break;
    case 3: r = s->a | v; s->cy = 0; break;
    default: r = s->a ^ v; s->cy = 0; break;
  }
  zn(s, (uint8_t)r);
  if (op != 5) s->a = (uint8_t)r;
}

static bool push8(Ctx* x, uint8_t v) { x->s->sp--; return x->e->wr(x->e->ctx, x->s->sp, v); }
static bool pop8(Ctx* x, uint8_t* v) { bool ok = x->e->rd(x->e->ctx, x->s->sp, v); x->s->sp++; return ok; }

uint8_t cpu_step(CpuState* s, const CpuEnv* e) {
  if (s->halted) return CR_HALT;
  Ctx x = { s, e };
  uint16_t pc = s->pc, saved_sp = s->sp;
  uint8_t op, imm = 0;
  uint16_t addr = 0;
  bool ok = fetch8(&x, &pc, &op);
  uint8_t cls = op >> 2;                                   // groups of four consecutive opcodes share an operation
  uint8_t r = op & 3;

  if (ok) {
    if (op == 0x00) {}
    else if (op == 0x01) { s->halted = 1; s->count++; s->pc = pc; return CR_HALT; }
    else if (op >= 0x10 && op <= 0x12) { ok = fetch8(&x, &pc, &imm); if (ok) *reg(s, r) = imm; }
    else if (op == 0x14) { ok = fetch16(&x, &pc, &addr); if (ok) { s->c = (uint8_t)addr; s->b = (uint8_t)(addr >> 8); } }
    else if (op == 0x15 || op == 0x16) { uint16_t bc = (uint16_t)((s->b << 8) | s->c); bc = (uint16_t)(op == 0x15 ? bc + 1 : bc - 1); s->b = (uint8_t)(bc >> 8); s->c = (uint8_t)bc; }
    else if (op >= 0x20 && op <= 0x28) { *reg(s, (uint8_t)((op - 0x20) / 3)) = *reg(s, (uint8_t)((op - 0x20) % 3)); }
    else if (op == 0x30) { ok = fetch16(&x, &pc, &addr) && e->rd(e->ctx, addr, &imm); if (ok) s->a = imm; }
    else if (op == 0x31) { ok = fetch16(&x, &pc, &addr) && e->wr(e->ctx, addr, s->a); }
    else if (op == 0x32) { ok = e->rd(e->ctx, (uint16_t)((s->b << 8) | s->c), &imm); if (ok) s->a = imm; }
    else if (op == 0x33) { ok = e->wr(e->ctx, (uint16_t)((s->b << 8) | s->c), s->a); }
    else if (op >= 0x40 && op <= 0x56 && r <= 2 && cls <= 0x15) { alu(s, (uint8_t)(cls - 0x10), *reg(s, r)); }     // 40 ADD, 44 SUB, 48 AND, 4C OR, 50 XOR, 54 CMP
    else if (op >= 0x58 && op <= 0x5D) { ok = fetch8(&x, &pc, &imm); if (ok) { static const uint8_t map[6] = {0, 1, 5, 2, 3, 4}; alu(s, map[op - 0x58], imm); } }
    else if ((op >= 0x60 && op <= 0x62) || (op >= 0x64 && op <= 0x66)) { uint8_t* p = reg(s, r); *p = (uint8_t)(op < 0x64 ? *p + 1 : *p - 1); zn(s, *p); }
    else if (op >= 0x70 && op <= 0x76) {
      ok = fetch16(&x, &pc, &addr);
      if (ok) {
        bool take = op == 0x70 || (op == 0x71 && s->z) || (op == 0x72 && !s->z) || (op == 0x73 && s->cy) || (op == 0x74 && !s->cy) || (op == 0x75 && s->n) || (op == 0x76 && !s->n);
        if (take) pc = addr;
      }
    }
    else if (op == 0x78) { ok = fetch16(&x, &pc, &addr) && push8(&x, (uint8_t)(pc >> 8)) && push8(&x, (uint8_t)pc); if (ok) pc = addr; }
    else if (op == 0x79) { uint8_t lo, hi; ok = pop8(&x, &lo) && pop8(&x, &hi); if (ok) pc = (uint16_t)(lo | (hi << 8)); }
    else if (op >= 0x7A && op <= 0x7C) { ok = push8(&x, *reg(s, (uint8_t)(op - 0x7A))); }
    else if (op >= 0x7E && op <= 0x80) { uint8_t v; ok = pop8(&x, &v); if (ok) *reg(s, (uint8_t)(op - 0x7E)) = v; }
    else if (op == 0x90) { s->cy = (s->a & 0x80) != 0; s->a = (uint8_t)(s->a << 1); zn(s, s->a); }
    else if (op == 0x91) { s->cy = s->a & 1; s->a = (uint8_t)(s->a >> 1); zn(s, s->a); }
    else if (op == 0xA0) { ok = fetch8(&x, &pc, &imm); if (ok) { s->sleep_ms = 0; e->out(e->ctx, imm, s->a); if (imm == 4) s->sleep_ms = (uint16_t)(s->a * 10u); } }
    else if (op == 0xA1) { ok = fetch8(&x, &pc, &imm); if (ok) s->a = e->in(e->ctx, imm); }
    else { s->count++; return CR_BADOP; }                  // pc stays at the bad instruction
  }
  if (!ok) { s->sp = saved_sp; return CR_FAULT; }          // nothing committed except what the failed instruction already did to registers it had not read yet
  s->pc = pc;
  s->count++;
  return CR_OK;
}

#endif  // ADIOS_CPU
