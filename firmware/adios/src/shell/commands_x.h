// External-memory commands (textually included by commands.cpp when ADIOS_VM is 1).
// Every byte below is read/written through the Arduino's own page cache (vm_*); the laptop only stores.
#include "../kernel/xmem.h"
#include "../kernel/xalloc.h"
#include "../kernel/vm.h"

// "0x1F" or decimal, up to 32 bits.
static bool parse_num32(const char* s, uint32_t* out) {
  uint32_t v = 0;
  uint8_t base = 10;
  if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
  if (!*s) return false;
  for (; *s; s++) {
    uint8_t d;
    if (*s >= '0' && *s <= '9') d = (uint8_t)(*s - '0');
    else if (base == 16 && (*s | 0x20) >= 'a' && (*s | 0x20) <= 'f') d = (uint8_t)((*s | 0x20) - 'a' + 10);
    else return false;
    if (v > 0x0FFFFFFFUL) return false;             // keeps v*base+d inside 32 bits without a division
    v = v * base + d;
  }
  *out = v;
  return true;
}

//                                       0         -1             -2                    -3                  -4                            -5              -6
static const char vm_msgs[] PROGMEM = "OK\0OUT OF RANGE\0LINK DOWN (cache only)\0ALL PAGES PINNED\0NO DATA (unwritten/lost)\0BAD ARGUMENT\0NO POOL MEMORY";
static const char xa_msgs[] PROGMEM = "OK\0BAD SIZE\0NO SPACE\0BAD HANDLE\0OUT OF RANGE\0NO FREE HANDLE";

//                                       -1 (XM_E_NEGOTIATE=-2 etc. index by -r)
static const char link_msgs[] PROGMEM = "\0NO LINK\0NO BRIDGE (stay 9600)\0HELLO FAILED (9600)\0NO POOL MEMORY";
static int8_t usage(const char* name);      // defined after the command table: prints "usage: " + the command's help text
static int8_t vm_fail(int8_t r) { print_msg(vm_msgs, (uint8_t)-r); CON.println(); return 1; }
static int8_t xa_fail(int8_t r) { print_msg(xa_msgs, (uint8_t)-r); CON.println(); return 1; }
static bool need_vm(void) {
  if (xmem_ready()) return true;
  CON.println(F("NO MEMORY LINK (link up)"));
  return false;
}

static int8_t cmd_link(uint8_t argc, char** argv) {
  const char* sub = argc > 1 ? argv[1] : "status";
  if (!strcmp_P(sub, PSTR("up"))) {
    int8_t r = xmem_link_up();
    if (r != XM_OK) { print_msg(link_msgs, (uint8_t)-r); CON.println(); return 1; }
  } else if (!strcmp_P(sub, PSTR("down"))) xmem_link_down();
  else if (strcmp_P(sub, PSTR("status"))) return usage(argv[0]);
  CON.print(xmem_linked() ? F("UP ") : F("DOWN ")); CON.print(xmem_baud()); CON.print(F(" BAUD ")); CON.print(xmem_capacity() / 1024); CON.println(F("KB"));
  return 0;
}

#if ADIOS_XCMDS
static int8_t cmd_xalloc(uint8_t argc, char** argv) {
  uint32_t n;
  if (argc < 2 || argc > 3 || !parse_num32(argv[1], &n) || (argc == 3 && strcmp_P(argv[2], PSTR("z")))) return usage(argv[0]);
  if (!need_vm()) return 1;
  int8_t h = xa_alloc(n);
  if (h < 0) return xa_fail(h);
  if (argc == 3) {                                     // zero-fill: otherwise the pages are "never written" and read as LOST
    uint8_t z[VM_PAGE_SIZE] = {0};
    uint32_t a; xa_resolve((uint8_t)h, 0, 0, &a);
    for (uint32_t off = 0; off < xa_size((uint8_t)h); off += VM_PAGE_SIZE) {
      int8_t r = vm_write(a + off, z, VM_PAGE_SIZE);
      if (r != VM_OK) { xa_free((uint8_t)h); return vm_fail(r); }
      xmem_yield();
    }
  }
  CON.print('X'); CON.print(h); CON.print(' '); CON.print(xa_size((uint8_t)h)); CON.println('B');
  return 0;
}

static int8_t cmd_xfree(uint8_t argc, char** argv) {
  uint16_t h;
  if (argc != 2 || !parse_u16(argv[1], &h) || h > 255) return usage(argv[0]);
  int8_t r = xa_free((uint8_t)h);
  if (r != XA_OK) return xa_fail(r);
  CON.print(F("FREED X")); CON.println(h);
  return 0;
}

static bool gen_xls(uint8_t i, Print& o, bool lcd) {
  if (i >= XA_SLOTS) return false;
  uint8_t h = (uint8_t)(i + 1);
  o.print('X'); o.print(h);
  if (!xa_live(h)) { o.print(FD(sd_7)); return true; }
  uint32_t a; xa_resolve(h, 0, 0, &a);
  o.print(' '); o.print(xa_size(h)); o.print(F("B @")); o.print(a / VM_PAGE_SIZE);
  return true;
}

// Common argument parsing for "H OFF [LEN]" commands: -100 = syntax error, else an XA_* code.
static int8_t x_range(char** argv, uint32_t len_default, uint32_t* addr, uint32_t* len, bool has_len) {
  uint16_t h; uint32_t off;
  if (!parse_u16(argv[1], &h) || h > 255 || !parse_num32(argv[2], &off)) return -100;
  *len = len_default;
  if (has_len && !parse_num32(argv[3], len)) return -100;
  return xa_resolve((uint8_t)h, off, *len, addr);
}

static int8_t cmd_xwrite(uint8_t argc, char** argv) {
  if (argc < 4) return usage(argv[0]);
  uint8_t b[SHELL_ARGV_MAX];
  uint8_t n = (uint8_t)(argc - 3);
  for (uint8_t i = 0; i < n; i++) {
    uint32_t v;
    if (!parse_num32(argv[3 + i], &v) || v > 255) { CON.println(F("BYTE 0..255 or 0x00..0xFF")); return 1; }
    b[i] = (uint8_t)v;
  }
  uint32_t addr, len;
  int8_t r = x_range(argv, n, &addr, &len, false);
  if (r == -100) return usage(argv[0]);
  if (r != XA_OK) return xa_fail(r);
  if (!need_vm()) return 1;
  r = vm_write(addr, b, n);
  if (r != VM_OK) return vm_fail(r);
  CON.println(FD(sd_6));
  return 0;
}

static int8_t cmd_xread(uint8_t argc, char** argv) {
  if (argc != 4) return usage(argv[0]);
  uint32_t addr, len;
  int8_t r = x_range(argv, 0, &addr, &len, true);
  if (r == -100 || len < 1 || len > 64) return usage(argv[0]);
  if (r != XA_OK) return xa_fail(r);
  if (!need_vm()) return 1;
  uint8_t b[4];                                                        // one LCD line at a time: a 64-byte buffer would be the deepest stack frame of the build
  uint32_t off; parse_num32(argv[2], &off);
  for (uint8_t i = 0; i < len; i += 4) {                               // 4 bytes per line: "0010 DEADBEEF" fits the LCD
    uint8_t n = (uint8_t)(len - i < 4 ? len - i : 4);
    r = vm_read(addr + i, b, n);
    if (r != VM_OK) return vm_fail(r);
    if (i) CON.println();
    CON.print((uint16_t)(off + i), HEX); CON.print(' ');
    for (uint8_t j = 0; j < n; j++) print_hex8(CON, b[j]);
  }
  CON.println();
  return 0;
}

static int8_t cmd_xsum(uint8_t argc, char** argv) {
  uint16_t h;
  if (argc != 2 || !parse_u16(argv[1], &h) || h > 255) return usage(argv[0]);
  uint32_t addr;
  if (xa_resolve((uint8_t)h, 0, 0, &addr) != XA_OK) return xa_fail(XA_E_HANDLE);
  if (!need_vm()) return 1;
  uint16_t crc = 0xFFFF;
  uint8_t b[VM_PAGE_SIZE];
  for (uint32_t off = 0; off < xa_size((uint8_t)h); off += VM_PAGE_SIZE) {
    int8_t r = vm_read(addr + off, b, VM_PAGE_SIZE);
    if (r != VM_OK) return vm_fail(r);
    for (uint8_t i = 0; i < VM_PAGE_SIZE; i++) crc = link_crc16(crc, b[i]);
    xmem_yield();
  }
  CON.print(F("CRC16 ")); print_hex8(CON, (uint8_t)(crc >> 8)); print_hex8(CON, (uint8_t)crc); CON.println();
  return 0;
}

#endif   // ADIOS_XCMDS

#if ADIOS_VMSTAT
// Cache and link statistics: label table + one value per line. One generator: the LCD pages through it.
static const char vms_labels[] PROGMEM = "HITS\0FAULTS\0HIT%\0EVICT\0WRBACK\0RESIDENT\0DIRTY\0PINNED\0FRAMES\0LINK TX\0RETRY\0TIMEOUT\0CRC";
static bool gen_vmstat(uint8_t i, Print& o, bool lcd) {
  if (i > 12) return false;
  VmStats s; vm_stats(&s);
  const LinkStats& l = xmem_client()->stats;
  uint32_t t = s.hits + s.faults;
  uint32_t v = 0;
  switch (i) {
    case 0: v = s.hits; break;
    case 1: v = s.faults; break;
    case 2: v = t ? (s.hits < 42949672UL ? s.hits * 100UL / t : s.hits / (t / 100 + 1)) : 0; break;
    case 3: v = s.evictions; break;
    case 4: v = s.writebacks; break;
    case 5: v = s.resident; break;
    case 6: v = s.dirty; break;
    case 7: v = s.pinned; break;
    case 8: v = vm_frames(); break;
    case 9: v = l.transactions; break;
    case 10: v = l.retries; break;
    case 11: v = l.timeouts; break;
    case 12: v = xmem_client()->rx.crc_err; break;
  }
  const char* m = vms_labels;
  for (uint8_t k = 0; k < i; k++) m += strlen_P(m) + 1;
  o.print((const __FlashStringHelper*)m); o.print(' '); o.print(v);
  return true;
}
#endif   // ADIOS_VMSTAT

#if ADIOS_XCMDS
static int8_t cmd_swap(uint8_t argc, char** argv) {
  if (!need_vm()) return 1;
  const char* a = argc > 1 ? argv[1] : "";
  const char* b = argc > 2 ? argv[2] : "";
  uint16_t n = 0;
  int8_t r = VM_OK;
  if (argc == 1) { CON.print(F("FRAMES ")); CON.print(vm_frames()); CON.print(F(" POLICY ")); CON.println(vm_policy() == VM_LRU ? F("LRU") : F("FIFO")); return 0; }
  else if (!strcmp_P(a, PSTR("sync"))) r = vm_sync();
  else if (!strcmp_P(a, PSTR("drop"))) vm_drop_clean();
  else if (!strcmp_P(a, PSTR("reset"))) vm_reset_stats();
  else if (!strcmp_P(a, PSTR("policy")) && (!strcmp_P(b, PSTR("fifo")) || !strcmp_P(b, PSTR("lru")))) vm_set_policy(b[0] == 'l' ? VM_LRU : VM_FIFO);
  else if (!strcmp_P(a, PSTR("frames")) && parse_u16(b, &n) && n >= 1 && n <= LINK_CACHE_FRAMES) r = vm_set_frames((uint8_t)n);
  else return usage(argv[0]);
  if (r != VM_OK) return vm_fail(r);
  CON.println(FD(sd_6));
  return 0;
}

#endif
#if ADIOS_XCMDS
// --- measurement ---------------------------------------------------------------------------------------
// membench: real per-operation times of the whole path (cache, protocol, USB, bridge and back).
// Four phases over a 768 B region (bigger than the 128 B cache): sequential write (with write-backs),
// cold sequential read (every page faults), cached re-read, random byte reads.
static const char mb_labels[] PROGMEM = "WRITE/page\0MISS/page\0HIT\0RAND";
static int8_t cmd_membench(uint8_t, char**) {
  if (!need_vm()) return 1;
  if (!xmem_linked()) { CON.println(F("LINK DOWN")); return 1; }
  const uint8_t PAGES = 24;
  int8_t h = xa_alloc((uint32_t)PAGES * VM_PAGE_SIZE);
  if (h < 0) return xa_fail(h);
  uint32_t base; xa_resolve((uint8_t)h, 0, 0, &base);
  uint8_t buf[VM_PAGE_SIZE];
  memset(buf, 0x5A, sizeof(buf));
  static const uint8_t ops[4] PROGMEM = { PAGES, PAGES, 200, 48 };
  uint16_t x = 1;
  int8_t r = VM_OK;
  uint16_t retry0 = xmem_client()->stats.retries;
  const char* m = mb_labels;
  for (uint8_t ph = 0; ph < 4 && r == VM_OK; ph++) {
    if (ph == 1) { vm_drop_clean(); vm_reset_stats(); }
    if (ph == 3) vm_reset_stats();
    uint8_t n = pgm_read_byte(&ops[ph]);
    uint32_t t0 = hal_micros();
    for (uint8_t i = 0; i < n && r == VM_OK; i++) {
      uint32_t a = base + (uint32_t)i * VM_PAGE_SIZE;
      if (ph == 0) r = vm_write(a, buf, VM_PAGE_SIZE);
      else if (ph == 1) r = vm_read(a, buf, VM_PAGE_SIZE);
      else if (ph == 2) r = vm_read(base + (uint32_t)(PAGES - 1) * VM_PAGE_SIZE, buf, 4);
      else { x = (uint16_t)(x * 25173 + 13849); r = vm_read(base + (x % (PAGES * VM_PAGE_SIZE)), buf, 1); }
      if (ph != 2) xmem_yield();
    }
    if (ph == 0 && r == VM_OK) r = vm_sync();           // the write-back of the last dirty pages belongs to the write
    if (r != VM_OK) break;
    uint32_t us = (hal_micros() - t0) / n;                              // printed per phase (the next phase starts its own clock after the print)
    CON.print((const __FlashStringHelper*)m); CON.print(' '); CON.print(us); CON.println(FD(sd_4));
    m += strlen_P(m) + 1;
  }
  xa_free((uint8_t)h);
  if (r != VM_OK) return vm_fail(r);
  VmStats st; vm_stats(&st);
  CON.print(F("RAND HIT ")); CON.print(st.hits); CON.print('/'); CON.print(st.hits + st.faults);
  CON.print(F(" RETRY ")); CON.println(xmem_client()->stats.retries - retry0);
  return 0;
}
#endif   // ADIOS_XCMDS
