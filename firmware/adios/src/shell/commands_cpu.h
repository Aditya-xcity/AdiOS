// `cpu` shell command: single-step trainer for AdiCPU-8 (textually included by commands.cpp when ADIOS_CPU is 1).
// The CPU runs here, on the Arduino; every memory access goes through the page cache (vm_read/vm_write).
// `run cpu [ADDR]` runs the same CPU as a scheduler task; this command is for stepping and looking.
#include "../kernel/cpu.h"

static CpuState dbg;                 // the trainer's own CPU state (the task keeps its own, in pool memory)
static bool     dbg_valid;

static bool dbg_rd(void*, uint16_t a, uint8_t* v) { return vm_read(a, v, 1) == VM_OK; }
static bool dbg_wr(void*, uint16_t a, uint8_t v) { return vm_write(a, &v, 1) == VM_OK; }
static void dbg_out(void*, uint8_t p, uint8_t v) {
  if (p == 0) CON.write(v);
  else if (p == 1) CON.println(v);
}
// 16-bit address, decimal or 0x hex
static bool parse_addr(const char* t, uint16_t* a) { uint32_t v; if (!parse_num32(t, &v) || v > 0xFFFF) return false; *a = (uint16_t)v; return true; }
static uint8_t dbg_in(void*, uint8_t p) { return p == 0 ? (uint8_t)(hal_millis() >> 2) : (uint8_t)hal_micros(); }

// Registers on the serial console, and a two-row trainer view on the LCD ("A=0A B=01 C=00 " / "PC=0104 Z0C1N0 ").
static void cpu_show(void) {
  char m[33];
  uint8_t n = 0;
  const char* names = "ABC";
  const uint8_t v[3] = { dbg.a, dbg.b, dbg.c };
  for (uint8_t i = 0; i < 3; i++) {
    m[n++] = names[i]; m[n++] = '=';
    m[n++] = "0123456789ABCDEF"[v[i] >> 4]; m[n++] = "0123456789ABCDEF"[v[i] & 15]; m[n++] = ' ';
  }
  m[n++] = ' ';
  m[n++] = 'P'; m[n++] = 'C'; m[n++] = '=';
  for (int8_t s = 12; s >= 0; s -= 4) m[n++] = "0123456789ABCDEF"[(dbg.pc >> s) & 15];
  m[n++] = ' ';
  m[n++] = 'Z'; m[n++] = (char)('0' + dbg.z); m[n++] = 'C'; m[n++] = (char)('0' + dbg.cy); m[n++] = 'N'; m[n++] = (char)('0' + dbg.n);
  while (n < 32) m[n++] = ' ';
  m[n] = 0;
  CON.write((const uint8_t*)m, 15); CON.println();
  CON.write((const uint8_t*)m + 16, 16); CON.println();
  CON.print(F("SP=")); print_hex8(CON, (uint8_t)(dbg.sp >> 8)); print_hex8(CON, (uint8_t)dbg.sp);
  CON.print(F(" N=")); CON.println(dbg.count);
  if (hal_lcd_present()) display_show_message(m);
}

static int8_t cmd_cpu(uint8_t argc, char** argv) {
  const char* sub = argc > 1 ? argv[1] : "regs";
  uint16_t n = 1, a = 0x0100;
  if (!dbg_valid) { cpu_reset(&dbg, 0x0100); dbg_valid = true; }
  if (!strcmp_P(sub, PSTR("reset"))) {
    if (argc > 2 && !parse_addr(argv[2], &a)) return usage(argv[0]);
    vm_drop_clean();                         // code is fetched afresh (the peripheral's image may have changed)
    cpu_reset(&dbg, a);
    cpu_show();
    return 0;
  }
  if (!strcmp_P(sub, PSTR("regs"))) { cpu_show(); return 0; }
  if (!strcmp_P(sub, PSTR("step"))) {
    if (!xmem_linked()) { CON.println(F("NO MEMORY LINK (link up)")); return 1; }
    if (argc > 2 && (!parse_u16(argv[2], &n) || n < 1 || n > 1000)) return usage(argv[0]);
    CpuEnv env = { dbg_rd, dbg_wr, dbg_out, dbg_in, 0 };
    uint8_t r = CR_OK;
    for (uint16_t i = 0; i < n && r == CR_OK; i++) { r = cpu_step(&dbg, &env); xmem_yield(); }
    if (r == CR_HALT) CON.println(F("HALTED"));
    else if (r == CR_FAULT) CON.println(F("MEM FAULT"));
    else if (r == CR_BADOP) CON.println(F("BAD OP"));
    cpu_show();
    return r == CR_FAULT || r == CR_BADOP ? 1 : 0;
  }
  if (!strcmp_P(sub, PSTR("mem"))) {
    uint16_t len = 16;
    if (argc < 3 || !parse_addr(argv[2], &a) || (argc > 3 && (!parse_u16(argv[3], &len) || len < 1 || len > 32))) return usage(argv[0]);
    if (!xmem_ready()) { CON.println(F("NO MEMORY LINK (link up)")); return 1; }
    uint8_t b[32];
    int8_t r = vm_read(a, b, len);
    if (r != VM_OK) return vm_fail(r);
    for (uint8_t i = 0; i < len; i++) {
      if ((i & 3) == 0) { if (i) CON.println(); CON.print((uint16_t)(a + i), HEX); CON.print(' '); }
      print_hex8(CON, b[i]);
    }
    CON.println();
    return 0;
  }
  return usage(argv[0]);
}
