#include "shell.h"
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../drivers/display.h"
#include "../utils/tokenize.h"
#include "../kernel/pool.h"
#include "../kernel/kernel.h"
#include "../kernel/sched.h"
#include "../kernel/tasks.h"
#include "../kernel/arcade.h"
#include "../kernel/anim.h"
#include "../kernel/syscall.h"
#if ADIOS_LANG
#include "../kernel/lang.h"
#endif
#if ADIOS_MUSIC
#include "../kernel/music.h"
#include "../kernel/music_core.h"
#endif
#include <avr/pgmspace.h>
#include <string.h>
// Strings used more than once are stored once (each F("..") literal is its own copy in flash).
#define FD(x) ((const __FlashStringHelper*)(x))
static const char sd_0[] PROGMEM = "off";
static const char sd_1[] PROGMEM = "RAM: ";
static const char sd_2[] PROGMEM = "LCD: ";
static const char sd_3[] PROGMEM = "FREE: ";
static const char sd_4[] PROGMEM = "us";
static const char sd_5[] PROGMEM = " blk";
static const char sd_6[] PROGMEM = "OK";
static const char sd_7[] PROGMEM = " free";
static const char sd_8[] PROGMEM = "VM";
static const char sd_9[] PROGMEM = "BUZZER BUSY";
static const char sd_10[] PROGMEM = "LCD NOT PRESENT";
static const char sd_11[] PROGMEM = " us";
static const char sd_12[] PROGMEM = "KILLED ";
static const char sd_13[] PROGMEM = "usage: ";
static const char sd_14[] PROGMEM = "PLAY ";
static const char sd_15[] PROGMEM = "STOPPED";
static const char sd_16[] PROGMEM = "NOT PLAYING";
static const char sd_17[] PROGMEM = "PAUSED";
static const char sd_18[] PROGMEM = "usage: sys N [a [b [c]]]";


#define CON (hal_console())

typedef int8_t (*CmdFn)(uint8_t argc, char** argv);

// ------------------------------------------------------------------ helpers
static void print_hex8(Print& o, uint8_t v) {
  if (v < 16) o.print('0');
  o.print(v, HEX);
}

// off / on / blink500 / heartbeat  (no spaces: must fit the 15-column LCD line)
static void print_led_state(Print& o, uint8_t id) {
  switch (led_mode(id)) {
    case LED_OFF:       o.print(FD(sd_0)); break;
    case LED_ON:        o.print(F("on")); break;
    case LED_BLINK:     o.print(F("blink")); o.print(led_period(id)); break;
    case LED_HEARTBEAT: o.print(F("heartbeat")); break;
  }
}

// "UP: h:mm:ss"; the serial form appends " (N s)".
static void print_uptime(Print& o, uint32_t s, bool lcd) {
  uint8_t m = (uint8_t)((s / 60UL) % 60);
  uint8_t x = (uint8_t)(s % 60);
  o.print(F("UP: "));
  o.print(s / 3600UL);
  o.print(':');
  if (m < 10) o.print('0');
  o.print(m);
  o.print(':');
  if (x < 10) o.print('0');
  o.print(x);
  if (!lcd) { o.print(F(" (")); o.print(s); o.print(F(" s)")); }
}

// ------------------------------------------------- generated (pageable) listings
// ONE generator per listing. Its text is exactly what the 15-column LCD shows; the serial form
// (lcd == false) is the same line plus a short technical note, so the two never drift apart and
// no description is stored twice. The viewer re-runs generators on demand, so long output needs
// no storage.
//
// Values that change by themselves (uptime) or depend on who measures them (stack gap at the
// caller's depth, display mode) are captured ONCE when the command runs. Scrolling re-runs the
// generator, so reading them live would make pages disagree with each other and with serial.
static struct {
  uint32_t up; uint16_t gap, untouched, task_max_us;
  uint8_t lcd_mode, pool_ok, live, overruns;
  PoolStats ps;
  union { PoolSnap pool; SchedEntry tasks[SCHED_SLOTS]; } u;    // which member is valid depends on the command
} snap;

#if ADIOS_POOLCMDS
static bool gen_blocks(uint8_t i, Print& o, bool lcd);
#endif
static bool gen_ps(uint8_t i, Print& o, bool lcd);
static bool gen_jobs(uint8_t i, Print& o, bool lcd);

static void take_snapshot(LineGen g) {
  snap.up = hal_uptime_s();
  snap.gap = hal_mem_gap_now();
  snap.untouched = hal_mem_gap_untouched();
  snap.lcd_mode = (uint8_t)display_mode();
  pool_stats(&snap.ps);
  snap.live = sched_live();
  snap.task_max_us = sched_stats()->max_run_us;
  snap.overruns = sched_stats()->overruns;
#if ADIOS_POOLCMDS
  if (g == gen_blocks) { pool_snapshot(&snap.u.pool); snap.pool_ok = pool_check(); }
  else
#endif
  if (g == gen_ps || g == gen_jobs) sched_snapshot(snap.u.tasks);
}

static bool gen_help(uint8_t i, Print& o, bool lcd);

static bool gen_about(uint8_t i, Print& o, bool lcd) {
  switch (i) {
    case 0: o.print(F("AdiOS v" ADIOS_VERSION_STR)); break;
    case 1: o.print(F("AVR 8-bit OS")); break;
    case 2: o.print(F("Cooperative")); break;
    case 3: o.print(F("No mem protect")); break;
    default: return false;
  }
  return true;
}

static bool gen_sysinfo(uint8_t i, Print& o, bool lcd) {
  uint8_t sig[3];
  switch (i) {
    case 0: o.print(F("OS: AdiOS " ADIOS_VERSION_STR)); break;
    case 1: {
      hal_signature(sig);
      bool ok = sig[0] == 0x1E && sig[1] == 0x95 && sig[2] == 0x0F;
      if (ok) { o.print(F("MCU: ATmega328P")); break; }
      o.print(F("SIG: "));
      print_hex8(o, sig[0]); print_hex8(o, sig[1]); print_hex8(o, sig[2]);
      o.print(F(" BAD"));
      if (!lcd) o.print(F(" (read unreliable, chip unverified)"));
      break;
    }
    case 2: o.print(F("CLK: ")); o.print((uint32_t)(F_CPU / 1000000UL)); o.print(F(" MHz")); break;
    case 3: o.print(F("FLASH: ")); o.print((uint32_t)FLASHEND + 1); o.print('B'); break;
    case 4: o.print(FD(sd_1)); o.print(hal_mem_sram_total()); o.print('B'); break;
    case 5: o.print(F("EEPROM: ")); o.print(hal_eeprom_size()); o.print('B'); break;
    case 6: {
      uint8_t f = hal_reset_flags();
      o.print(F("RESET: "));
      o.print(!f ? F("n/a") : (f & _BV(PORF)) ? F("PWR") : (f & _BV(EXTRF)) ? F("EXT")
              : (f & _BV(BORF)) ? F("BOD") : (f & _BV(WDRF)) ? F("WDT") : F("?"));
      break;
    }
    case 7:
      o.print(FD(sd_2));
      if (hal_lcd_present()) { o.print(F("0x")); o.print(hal_lcd_addr(), HEX); } else o.print(F("ABSENT"));
      break;
    case 8:
      o.print(F("BUZ: D")); o.print(PIN_BUZZER); o.print(buzzer_tone_mode() ? F(" TONE") : F(" DC"));
      break;
    case 9: o.print(F("LED R:D")); o.print(PIN_LED_RED); o.print(F(" G:D")); o.print(PIN_LED_GREEN); break;
    default: return false;
  }
  return true;
}

static bool gen_status(uint8_t i, Print& o, bool lcd) {
  switch (i) {
    case 0: print_uptime(o, snap.up, lcd); break;
    case 1: o.print(F("RED: ")); print_led_state(o, HAL_LED_RED); break;
    case 2: o.print(F("GRN: ")); print_led_state(o, HAL_LED_GREEN); break;
    case 3: o.print(F("SOUND: ")); o.print(buzzer_enabled() ? F("on") : FD(sd_0)); break;
    case 4: o.print(F("ALERTS: ")); o.print(shell_alerts() ? F("on") : FD(sd_0)); break;
    case 5:
      o.print(FD(sd_2));
      if (!hal_lcd_present()) { o.print(F("n/a")); break; }
      switch ((DispMode)snap.lcd_mode) {
        case DISP_BOOT:     o.print(F("boot")); break;
        case DISP_TERMINAL: o.print(F("terminal")); break;
        case DISP_VIEW:     o.print(F("viewer")); break;
        case DISP_STATUS:   o.print(F("status")); break;
        case DISP_MESSAGE:  o.print(F("message")); break;
      }
      break;
    case 6: o.print(FD(sd_3)); o.print(snap.gap); o.print('B'); break;
    case 7: o.print(F("TASKS: ")); o.print(snap.live); o.print('/'); o.print(SCHED_SLOTS); break;
    case 8: o.print(F("TASKMAX: ")); o.print(snap.task_max_us); o.print(FD(sd_4)); break;
    case 9: o.print(kernel_fault_code() ? F("KERNEL: FAULT") : F("KERNEL: ok")); break;
    case 11: o.print(F("SCHEDGAP: ")); o.print(sched_stats()->max_gap_ms); o.print(F("ms")); break;
    case 10: o.print(F("RXERR: ")); o.print(uart.errors(0)); o.print('/'); o.print(uart.errors(1)); o.print('/'); o.print(uart.errors(2)); break;
    default: return false;
  }
  return true;
}

static bool gen_mem(uint8_t i, Print& o, bool lcd) {
  switch (i) {
    case 0: o.print(FD(sd_1)); o.print(hal_mem_sram_total()); o.print('B'); break;
    case 1: o.print(F("STATIC: ")); o.print(hal_mem_static_bytes()); o.print('B'); break;
    case 2: o.print(F("POOL: " )); o.print(POOL_BYTES); o.print(F("B 8x32")); break;
    case 3: o.print(F("ALLOC: ")); o.print(snap.ps.used); o.print(FD(sd_5)); break;
    case 4: o.print(FD(sd_3)); o.print(snap.ps.free_blocks); o.print(FD(sd_5)); break;
    case 5: o.print(F("STK NOW: ")); o.print(snap.gap); o.print('B'); break;
    case 6: o.print(F("STK MIN: ")); o.print(snap.untouched); o.print('B'); break;
    case 7: o.print(hal_mem_heap_used() ? F("HEAP: IN USE") : F("HEAP: unused")); break;
    default: return false;
  }
  return true;
}

#if ADIOS_POOLCMDS
// One line per pool block (+ a structural check). From a snapshot: stable while tasks run.
static bool gen_blocks(uint8_t i, Print& o, bool lcd) {
  if (i == POOL_BLOCKS) {
    o.print(F("CHECK: ")); o.print(snap.pool_ok ? FD(sd_6) : F("CORRUPT"));
    return true;
  }
  if (i > POOL_BLOCKS) return false;
  PoolBlk b;
  pool_snap_block(&snap.u.pool, i, &b);
  o.print('B'); o.print(i);
  if (!b.used) { o.print(FD(sd_7)); return true; }
  o.print(' ');
  if (b.owner == OWNER_KERNEL) o.print('K'); else if (b.owner == OWNER_VM) o.print(FD(sd_8)); else { o.print('T'); o.print(b.owner); }
  if (b.is_head) { o.print(F(" H")); o.print(b.handle); o.print(F(" x")); o.print(b.run); }
  else o.print(F(" +cont"));
  return true;
}

#endif   // ADIOS_POOLCMDS
static const char st_codes[] PROGMEM = "?\0RDY\0RUN\0WAI\0PAU\0END";
static const char st_words[] PROGMEM = "?\0READY\0RUNNING\0WAITING\0PAUSED\0TERMINATED";
static void print_state(Print& o, uint8_t st, bool code) {
  const char* t = code ? st_codes : st_words;
  if (st > TS_TERMINATED) st = 0;
  while (st--) t += strlen_P(t) + 1;
  o.print((const __FlashStringHelper*)t);
}

// "PID NAME ST" header, then one line per task from the snapshot: "01 COUNT WAI". The serial form
// adds the state word and a type-specific value.
static bool gen_tasks(uint8_t i, Print& o, bool lcd, bool live_only) {
  if (i == 0) { o.print(F("PID NAME ST")); return true; }
  uint8_t want = i - 1, k = 0;
  for (uint8_t sl = 0; sl < SCHED_SLOTS; sl++) {
    const SchedEntry* e = &snap.u.tasks[sl];
    if (!e->pid || (live_only && e->state == TS_TERMINATED)) continue;
    if (k++ != want) continue;
    if (e->pid < 10) o.print('0');
    o.print(e->pid);
    o.print(' ');
    const char* nm = sched_type_name(e->type);
    o.print((const __FlashStringHelper*)nm);
    for (uint8_t n = strlen_P(nm); n < 5; n++) o.print(' ');
    o.print(' ');
    if (lcd) { print_state(o, e->state, true); return true; }
    print_state(o, e->state, true);
    o.print(' '); print_state(o, e->state, false);
    switch (e->type) {
      case TT_COUNT: o.print(F(" n=")); o.print(e->info); break;
      case TT_TIMER: o.print(F(" left=")); o.print(e->info); o.print('s'); break;
      case TT_LED:   o.print(e->info ? F(" green") : F(" red")); break;
#if ADIOS_MUSIC
      case TT_SONG:  o.print(F(" note ")); o.print(e->info); break;
#endif
    }
    return true;
  }
  if (k == 0 && i == 1) { o.print(F("NO TASKS")); return true; }
  return false;
}
static bool gen_ps(uint8_t i, Print& o, bool lcd)   { return gen_tasks(i, o, lcd, false); }
static bool gen_jobs(uint8_t i, Print& o, bool lcd) { return gen_tasks(i, o, lcd, true); }

#if ADIOS_DEBUG
// Fixed long sentence used to test word wrapping through both display paths.
static const char WRAP_TEXT[] PROGMEM = "alpha beta supercalifragilisticexpialidocious end 012345";   // fits everywhere
static const char WRAP_LONG[] PROGMEM =                                                            // 98 chars: exceeds
    "alpha beta gamma delta epsilon supercalifragilisticexpialidocious  end of text 0123456789ABCDEFGHIJ";  // the 63-char limit
static bool gen_wraptest(uint8_t i, Print& o, bool) {
  if (i == 0) { o.print((const __FlashStringHelper*)WRAP_TEXT); return true; }
  if (i == 1) { o.print((const __FlashStringHelper*)WRAP_LONG); return true; }
  return false;
}
#endif

// ----------------------------------------------------------------- commands
static int8_t cmd_help(uint8_t argc, char** argv);

static int8_t cmd_version(uint8_t, char**) {
  CON.println(F("AdiOS " ADIOS_VERSION_STR ADIOS_BUILD_TAG "  build " __DATE__ " " __TIME__));
  return 0;
}

static int8_t cmd_clear(uint8_t, char**) {
  CON.print(F("\x1b[2J\x1b[H"));   // ANSI: clear screen, home cursor
  return 0;
}

static int8_t cmd_uptime(uint8_t, char**) { print_uptime(CON, hal_uptime_s(), false); CON.println(); return 0; }

static int8_t cmd_reboot(uint8_t, char**) {
  CON.println(F("Rebooting..."));
  sched_shutdown();                         // tasks release the buzzer, restore LEDs, free their memory
  led_set(HAL_LED_GREEN, LED_OFF, 0);       // shutdown: green off
  hal_led_write(HAL_LED_GREEN, false);
  buzzer_set_enabled(false);                // never leave the buzzer driven across a reset
  display_out_end();
  display_render_now();                     // show the message before the reset
  hal_reboot();
}

static int8_t cmd_led(uint8_t argc, char** argv) {
  static const char usage[] PROGMEM =
      "usage: led <red|green> <on|off|blink [ms]|heartbeat|auto>";
  if (argc < 3) { CON.println((const __FlashStringHelper*)usage); return 1; }
  uint8_t id;
  if (!strcmp_P(argv[1], PSTR("red"))) id = HAL_LED_RED;
  else if (!strcmp_P(argv[1], PSTR("green"))) id = HAL_LED_GREEN;
  else { CON.println(F("LED: RED OR GREEN")); return 1; }

  const char* a = argv[2];
  LedMode m;
  uint16_t ms = 0;
  bool is_auto = false;
  if (!strcmp_P(a, PSTR("on"))) m = LED_ON;
  else if (!strcmp_P(a, PSTR("off"))) m = LED_OFF;
  else if (!strcmp_P(a, PSTR("heartbeat"))) m = LED_HEARTBEAT;
  else if (!strcmp_P(a, PSTR("auto"))) { m = (id == HAL_LED_GREEN) ? LED_ON : LED_OFF; is_auto = true; }
  else if (!strcmp_P(a, PSTR("blink"))) {
    ms = 500;
    if (argc > 3 && (!parse_u16(argv[3], &ms) || ms < 50 || ms > 5000)) {
      CON.println(F("BLINK 50..5000 MS"));
      return 1;
    }
    m = LED_BLINK;
  } else { CON.println((const __FlashStringHelper*)usage); return 1; }

  led_set(id, m, ms);
  CON.print(F("LED "));
  CON.print(id == HAL_LED_RED ? F("RED ") : F("GREEN "));
  if (is_auto) CON.println(F("AUTO"));
  else switch (m) {
    case LED_ON:        CON.println(F("ON")); break;
    case LED_OFF:       CON.println(F("OFF")); break;
    case LED_HEARTBEAT: CON.println(F("HEARTBEAT")); break;
    case LED_BLINK:     CON.print(F("BLINK ")); CON.println(ms); break;
  }
  return 0;
}

#if ADIOS_BUZZER
static int8_t cmd_beep(uint8_t, char**) {
  if (!buzzer_enabled()) { CON.println(F("sound is off (use: sound on)")); return 1; }
  if (!buzzer_play(BZ_BEEP)) { CON.println(FD(sd_9)); return 1; }
  CON.println(FD(sd_6));
  return 0;
}

static int8_t cmd_sound(uint8_t argc, char** argv) {
  if (argc >= 2 && !strcmp_P(argv[1], PSTR("on")))  { buzzer_set_enabled(true);  CON.println(FD(sd_6)); return 0; }
  if (argc >= 2 && !strcmp_P(argv[1], PSTR("off"))) { buzzer_set_enabled(false); CON.println(FD(sd_6)); return 0; }
  if (argc >= 2 && !strcmp_P(argv[1], PSTR("tone"))) { buzzer_set_tone_mode(true);  CON.println(F("drive: tone (square wave, for passive buzzers)")); return 0; }
  if (argc >= 2 && !strcmp_P(argv[1], PSTR("dc")))   { buzzer_set_tone_mode(false); CON.println(F("drive: dc (steady level, for active buzzers)")); return 0; }
  if (argc >= 2 && !strcmp_P(argv[1], PSTR("test"))) {
    // Diagnostic for the unverified buzzer type: three distinct square-wave pitches, then a DC level.
    if (!buzzer_enabled()) { CON.println(F("sound is off (use: sound on)")); return 1; }
    if (!buzzer_play(BZ_DIAG)) { CON.println(FD(sd_9)); return 1; }
    CON.println(F("440 880 1320 DC"));
    return 0;
  }
  CON.println(F("usage: sound <on|off|tone|dc|test>"));
  return 1;
}

static int8_t cmd_alerts(uint8_t argc, char** argv) {
  if (argc == 2 && !strcmp_P(argv[1], PSTR("on")))  { shell_alerts_set(true);  CON.println(F("ALERTS ON")); return 0; }
  if (argc == 2 && !strcmp_P(argv[1], PSTR("off"))) { shell_alerts_set(false); CON.println(F("ALERTS OFF")); return 0; }
  CON.println(F("usage: alerts <on|off>"));
  return 1;
}

#endif   // ADIOS_BUZZER (beep, sound, alerts)

#if ADIOS_DEBUG
#define LCD_USAGE "lcd <clear|status|dump|print TEXT>"
#else
#define LCD_USAGE "lcd <clear|status|print TEXT>"
#endif

static int8_t cmd_lcd(uint8_t argc, char** argv) {
  static const char usage[] PROGMEM = "usage: " LCD_USAGE;
  if (argc < 2) { CON.println((const __FlashStringHelper*)usage); return 1; }
  if (!hal_lcd_present()) { CON.println(FD(sd_10)); return 1; }
  if (!strcmp_P(argv[1], PSTR("clear")))  { display_clear_output(); CON.println(FD(sd_6)); return 0; }
  if (!strcmp_P(argv[1], PSTR("status"))) { display_show_status();  CON.println(FD(sd_6)); return 0; }
#if ADIOS_DEBUG
  if (!strcmp_P(argv[1], PSTR("dump")))   { display_dump(CON); return 0; }
#endif
  if (!strcmp_P(argv[1], PSTR("print"))) {
    if (argc < 3) { CON.println(F("usage: lcd print TEXT")); return 1; }
    char buf[DISP_MSG_MAX + 1];
    uint8_t n = 0;
    bool trunc = false;
    for (uint8_t i = 2; i < argc && !trunc; i++) {
      if (i > 2) { if (n < DISP_MSG_MAX) buf[n++] = ' '; else trunc = true; }
      for (const char* s = argv[i]; *s; s++) {
        if (n >= DISP_MSG_MAX) { trunc = true; break; }
        buf[n++] = *s;
      }
    }
    buf[n] = 0;
    display_show_message(buf);
    if (trunc) { CON.print(F("TRUNCATED TO ")); CON.println(DISP_MSG_MAX); }
    else CON.println(FD(sd_6));
    return 0;
  }
  CON.println((const __FlashStringHelper*)usage);
  return 1;
}

#if ADIOS_DEBUG
// Prints N short lines through the normal (ring) path to exercise overflow handling.
static int8_t cmd_testout(uint8_t argc, char** argv) {
  uint16_t n;
  if (argc != 2 || !parse_u16(argv[1], &n) || n > 99) { CON.println(F("usage: testout <0-99>")); return 1; }
  for (uint8_t i = 1; i <= n; i++) {
    CON.print('L');
    if (i < 10) CON.print('0');
    CON.print(i);
    CON.println(F(" ring test"));
  }
  return 0;
}
// Times real LCD writes: 20 alternating full frames (2 x 16 cells). Result in microseconds.
static int8_t cmd_lcdbench(uint8_t, char**) {
  if (!hal_lcd_present()) { CON.println(FD(sd_10)); return 1; }
  char row[16];                              // built on the stack: literals would cost static SRAM
  uint32_t t0 = micros();
  for (uint8_t i = 0; i < 20; i++) {
    for (uint8_t k = 0; k < 16; k++) row[k] = (char)((i & 1) ? 'A' + k : 'a' + k);
    hal_lcd_write(0, 0, row, 16);
    for (uint8_t k = 0; k < 16; k++) row[k] = (char)((i & 1) ? '0' + (k % 10) : '9' - (k % 10));
    hal_lcd_write(0, 1, row, 16);
  }
  uint32_t full = (micros() - t0) / 20;
  t0 = micros();
  for (uint8_t i = 0; i < 20; i++) { row[0] = (i & 1) ? 'x' : 'y'; hal_lcd_write(5, 0, row, 1); }
  uint32_t one = (micros() - t0) / 20;
  display_invalidate();                      // we scribbled on the LCD: repaint on the next render
  CON.print(F("full frame (32 cells): ")); CON.print(full); CON.println(FD(sd_11));
  CON.print(F("single cell write    : ")); CON.print(one); CON.println(FD(sd_11));
  CON.print(F("I2C clock            : ")); CON.print((uint32_t)LCD_I2C_HZ); CON.println(F(" Hz"));
  CON.print(F("NACKs in 2000 writes : ")); CON.println(hal_lcd_i2c_soak(2000));
  return 0;
}
// Same long sentence through the ring path (word wrap while capturing).
static int8_t cmd_testwrap(uint8_t, char**) {
  CON.println((const __FlashStringHelper*)WRAP_TEXT);
  return 0;
}
#endif


// NUL-separated message lists in flash: n-th message costs only its characters.
static void print_msg(const char* tbl, uint8_t n) {
  while (n--) tbl += strlen_P(tbl) + 1;
  CON.print((const __FlashStringHelper*)tbl);
}
static const char pool_msgs[] PROGMEM = "\0BAD SIZE 1-256\0NO MEMORY\0BAD HANDLE\0OWNED BY \0DOUBLE FREE\0OUT OF RANGE\0POOL CORRUPT";

static void print_pool_err(int8_t r, uint8_t handle) {
  print_msg(pool_msgs, (uint8_t)-r);
  if (r == POOL_E_OWNER) {
    uint8_t o = pool_owner_of(handle);
    if (o == OWNER_KERNEL) CON.print('K'); else if (o == OWNER_VM) CON.print(FD(sd_8)); else { CON.print('T'); CON.print(o); }
  }
  CON.println();
  if (r == POOL_E_CORRUPT) kernel_fault(KF_POOL);
}

#if ADIOS_POOLCMDS
static int8_t cmd_alloc(uint8_t argc, char** argv) {
  uint16_t size;
  if (argc != 2 || !parse_u16(argv[1], &size)) { CON.println(F("usage: alloc SIZE")); return 1; }
  uint8_t h;
  int8_t r = pool_alloc(OWNER_KERNEL, size, &h);
  if (r != POOL_OK) { print_pool_err(r, 0); return 1; }
  CON.print('H'); CON.print(h); CON.print(' '); CON.print(size); CON.print(F("B "));
  CON.print((size + POOL_BLOCK_SIZE - 1) / POOL_BLOCK_SIZE); CON.println(F("blk"));
  return 0;
}

static int8_t cmd_free(uint8_t argc, char** argv) {
  uint16_t h;
  if (argc != 2 || !parse_u16(argv[1], &h)) { CON.println(F("usage: free ID")); return 1; }
  if (h > 63) { CON.println(F("BAD HANDLE")); return 1; }
  int8_t r = pool_free(OWNER_KERNEL, (uint8_t)h);
  if (r != POOL_OK) { print_pool_err(r, (uint8_t)h); return 1; }
  CON.print(F("FREED H")); CON.println(h);
  return 0;
}

#endif   // ADIOS_POOLCMDS
//                                   -1 slot            -2 type     -3 no task     -4 state         -5 -        -6 nomem        -7 busy          -8 arg           -9 off
static const char sched_msgs[] PROGMEM = "\0NO SLOT (4 MAX)\0BAD TASK\0NO TASK \0WRONG STATE\0?\0NO MEMORY\0BUZZER BUSY\0BAD ARGUMENT\0SOUND OFF";
static_assert(SCHED_SLOTS == 4, "message text says 4 slots");

static void print_sched_err(int8_t r, uint8_t pid) {
  print_msg(sched_msgs, (uint8_t)-r);
  if (r == SCHED_E_NOTASK) CON.print(pid);
  CON.println();
}

void commands_print_sched_error(int8_t r) { print_sched_err(r, 0); }

// Valid argument ranges per task type, instead of a generic "BAD ARGUMENT".
static void print_run_range(uint8_t type) {
  CON.print(F("usage: run "));
  switch (type) {
    case TT_COUNT: CON.println(F("count [100..60000 ms]")); break;
    case TT_TIMER: CON.println(F("timer 1..65535 sec")); break;
    case TT_LED:   CON.println(F("led red|green [50..5000 ms]")); break;
#if ADIOS_LANG
    case TT_PROG:  CON.println(F("prog")); break;
#endif
#if ADIOS_CPU
    case TT_CPU:   CON.println(F("cpu [0..65535]")); break;
#endif
#if ADIOS_MUSIC
    case TT_SONG:  CON.print(F("song 1..")); CON.println(music_song_count()); break;
#endif
  }
}

static int8_t cmd_run(uint8_t argc, char** argv) {
  if (argc < 2) {
    CON.println(F("usage: run count [ms] | timer SEC | led red|green [ms]"
#if ADIOS_MUSIC
                  " | song ID"
#endif
                  ));
    return 1;
  }
  uint8_t type = 0xFF;
  for (uint8_t i = 0; i < TT_NTYPES; i++)
    if (strcasecmp_P(argv[1], sched_type_name(i)) == 0) type = i;
  uint16_t a = 0, b = 0;
  bool ok = true;
  switch (type) {
    case TT_COUNT: if (argc > 2) ok = parse_u16(argv[2], &a); break;
    case TT_TIMER: ok = argc == 3 && parse_u16(argv[2], &a); break;
    case TT_LED:
      ok = argc >= 3 && (!strcmp_P(argv[2], PSTR("red")) || !strcmp_P(argv[2], PSTR("green")));
      if (ok) a = argv[2][0] == 'g';
      if (ok && argc > 3) ok = parse_u16(argv[3], &b);
      break;
#if ADIOS_MUSIC
    case TT_SONG: ok = argc == 3 && parse_u16(argv[2], &a); break;
#endif
#if ADIOS_LANG
    case TT_PROG: ok = argc == 2; break;
#endif
#if ADIOS_CPU
    case TT_CPU: ok = argc <= 3 && (argc < 3 || parse_u16(argv[2], &a)); break;
#endif
  }
  if (type == 0xFF) { print_sched_err(SCHED_E_TYPE, 0); return 1; }
  if (!ok) { print_run_range(type); return 1; }
  uint8_t pid;
  int8_t r;
#if ADIOS_LANG
  if (type == TT_PROG && !lang_line_count(prog_store())) { CON.println(F("NO PROGRAM (type: 10 print 1)")); return 1; }
#endif
#if ADIOS_MUSIC
  if (type == TT_SONG) { int16_t pr = music_play((uint8_t)a, hal_millis()); r = pr > 0 ? SCHED_OK : (int8_t)pr; pid = (uint8_t)pr; }
  else
#endif
  r = sched_create(type, a, b, hal_millis(), &pid);
  if (r != SCHED_OK) { if (r == SCHED_E_ARG) print_run_range(type); else print_sched_err(r, 0); return 1; }
  CON.print(F("PID ")); CON.print(pid); CON.print(' ');
  CON.println((const __FlashStringHelper*)sched_type_name(type));
  return 0;
}

static int8_t task_cmd(uint8_t argc, char** argv, uint8_t op) {
  uint16_t pid;
  if (op == 0 && argc == 2 && !strcmp_P(argv[1], PSTR("all"))) {        // kill all: every live task, each through the normal kill path
    SchedEntry e[SCHED_SLOTS];
    sched_snapshot(e);
    uint8_t n = 0;
    for (uint8_t i = 0; i < SCHED_SLOTS; i++)
      if (e[i].pid && e[i].state != TS_TERMINATED && sched_kill(e[i].pid) == SCHED_OK) n++;
    CON.print(FD(sd_12)); CON.print(n); CON.println(n == 1 ? F(" TASK") : F(" TASKS"));
    return 0;
  }
  if (argc != 2 || !parse_u16(argv[1], &pid) || pid > 255) {
    CON.print(FD(sd_13)); CON.print(argv[0]); CON.println(op == 0 ? F(" PID(1..14)|all") : F(" PID(1..14)"));
    return 1;
  }
  int8_t r = op == 0 ? sched_kill((uint8_t)pid) : op == 1 ? sched_pause((uint8_t)pid) : sched_resume((uint8_t)pid, hal_millis());
  if (r != SCHED_OK) { print_sched_err(r, (uint8_t)pid); return 1; }
  CON.print(op == 0 ? FD(sd_12) : op == 1 ? F("PAUSED ") : F("RESUMED "));
  CON.println(pid);
  return 0;
}
static int8_t cmd_kill(uint8_t argc, char** argv)   { return task_cmd(argc, argv, 0); }
static int8_t cmd_pause(uint8_t argc, char** argv)  { return task_cmd(argc, argv, 1); }
static int8_t cmd_resume(uint8_t argc, char** argv) { return task_cmd(argc, argv, 2); }


#if ADIOS_MUSIC
// " 1 Twinkle": column 0 is reserved for the selector mark. Serial adds the length and tempo.
static bool gen_songs(uint8_t i, Print& o, bool lcd) {
  const SongInfo* sg = music_song(i);
  if (!sg) return false;
  o.print(F(" ")); o.print(i + 1); o.print(' ');
  o.print((const __FlashStringHelper*)pgm_read_word(&sg->name));
  return true;
}

static void print_song_list(bool select) {
  hal_console_capture(false);
  display_set_generator(gen_songs);
  if (select) { MusicStatus st; music_status(&st); display_select_next(st.song ? st.song - 1 : 0); }
  for (uint8_t k = 0; gen_songs(k, CON, false); k++) CON.println();
}

static int8_t cmd_song(uint8_t argc, char** argv) {
  static const char usage[] PROGMEM = "usage: song [ID|list|play ID|stop|pause|resume|next|prev|status]";
  if (argc == 1) { print_song_list(true); return 0; }               // no argument: open the selector
  const char* sub = argv[1];
  MusicStatus st;
  music_status(&st);
  uint8_t n = music_song_count();
  bool shorthand = argc == 2 && sub[0] >= '0' && sub[0] <= '9';          // "song 3" = "song play 3"
  if (!strcmp_P(sub, PSTR("list"))) { print_song_list(false); return 0; }
  if (shorthand || !strcmp_P(sub, PSTR("play"))) {
    uint16_t id;
    if (argc != (shorthand ? 2 : 3) || !parse_u16(argv[argc - 1], &id) || id < 1 || id > n) { CON.print(F("usage: song [play] 1..")); CON.println(n); return 1; }
    int16_t r = music_play((uint8_t)id, hal_millis());
    if (r <= 0) { print_sched_err((int8_t)r, 0); return 1; }
    CON.print(FD(sd_14)); CON.println(id);
    return 0;
  }
  if (!strcmp_P(sub, PSTR("next")) || !strcmp_P(sub, PSTR("prev"))) {
    uint8_t base = st.live ? st.song : music_last();
    uint8_t id = sub[0] == 'n' ? (uint8_t)(base % n + 1) : (uint8_t)(base <= 1 ? n : base - 1);
    int16_t r = music_play(id, hal_millis());
    if (r <= 0) { print_sched_err((int8_t)r, 0); return 1; }
    CON.print(FD(sd_14)); CON.println(id);
    return 0;
  }
  if (!strcmp_P(sub, PSTR("stop"))) { CON.println(music_stop() ? FD(sd_15) : FD(sd_16)); return 0; }
  if (!strcmp_P(sub, PSTR("pause")) || !strcmp_P(sub, PSTR("resume"))) {
    if (!st.live) { CON.println(FD(sd_16)); return 1; }
    int8_t r = sub[0] == 'p' ? sched_pause(st.pid) : sched_resume(st.pid, hal_millis());
    if (r != SCHED_OK) { print_sched_err(r, st.pid); return 1; }
    CON.println(sub[0] == 'p' ? FD(sd_17) : F("RESUMED"));
    return 0;
  }
  if (!strcmp_P(sub, PSTR("status"))) {
    if (!st.song) { CON.println(F("NO SONG YET")); return 0; }
    const SongInfo* sg = music_song(st.song - 1);
    CON.print(F("SONG ")); CON.print(st.song); CON.print(' ');
    CON.println((const __FlashStringHelper*)pgm_read_word(&sg->name));
    if (!st.live) { CON.println(FD(sd_15)); return 0; }
    CON.print(st.state == TS_PAUSED ? FD(sd_17) : F("PLAYING")); CON.print(F(" PID ")); CON.println(st.pid);
    CON.print(F("NOTE ")); CON.print(st.note); CON.print('/'); CON.println(st.count);
    return 0;
  }
  CON.println((const __FlashStringHelper*)usage);
  return 1;
}
#endif

#if ADIOS_DEBUG
// Diagnostic probes (debug builds only): bounds-checked access through a handle, as the shell.
static int8_t cmd_peek(uint8_t argc, char** argv) {
  uint16_t h, off, n;
  if (argc != 4 || !parse_u16(argv[1], &h) || !parse_u16(argv[2], &off) || !parse_u16(argv[3], &n) || n > 8 || h > 63) {
    CON.println(F("usage: peek H OFF N(<=8)")); return 1;
  }
  uint8_t b[8];
  int8_t r = pool_read(OWNER_KERNEL, (uint8_t)h, off, b, (uint8_t)n);
  if (r != POOL_OK) { print_pool_err(r, (uint8_t)h); return 1; }
  for (uint8_t i = 0; i < n; i++) { if (b[i] < 16) CON.print('0'); CON.print(b[i], HEX); }
  CON.println();
  return 0;
}
static int8_t cmd_poke(uint8_t argc, char** argv) {
  uint16_t h, off, v;
  if (argc != 4 || !parse_u16(argv[1], &h) || !parse_u16(argv[2], &off) || !parse_u16(argv[3], &v) || v > 255 || h > 63) {
    CON.println(F("usage: poke H OFF VAL")); return 1;
  }
  uint8_t b = (uint8_t)v;
  int8_t r = pool_write(OWNER_KERNEL, (uint8_t)h, off, &b, 1);
  if (r != POOL_OK) { print_pool_err(r, (uint8_t)h); return 1; }
  CON.println(FD(sd_6));
  return 0;
}
// sys N [a [b [c]]]: raw syscall from the shell context (invalid-call tests).
static int8_t cmd_sys(uint8_t argc, char** argv) {
  uint16_t v[4] = {0, 0, 0, 0};
  if (argc < 2 || argc > 5) { CON.println(FD(sd_18)); return 1; }
  for (uint8_t i = 1; i < argc; i++) if (!parse_u16(argv[i], &v[i - 1])) { CON.println(FD(sd_18)); return 1; }
  if (v[0] > 255) { CON.println(F("R=-8")); return 0; }
  CON.print(F("R=")); CON.println(syscall((uint8_t)v[0], v[1], v[2], v[3]));
  return 0;
}
static int8_t cmd_sysbench(uint8_t, char**) {
  volatile uint8_t nop = SYS_NOP, al = SYS_ALLOC, fr = SYS_FREE;    // opaque: the loops must not be optimised away
  volatile int16_t sink = 0;
  uint32_t t0 = hal_micros();
  for (uint16_t i = 0; i < 2000; i++) sink = syscall(nop, 0, 0, 0);
  uint32_t nop_us = hal_micros() - t0;
  t0 = hal_micros();
  for (uint16_t i = 0; i < 500; i++) { int16_t h = syscall(al, 8, 0, 0); sink = syscall(fr, (uint16_t)h, 0, 0); }
  uint32_t pair_us = hal_micros() - t0;
  (void)sink;
  CON.print(F("NOP syscall: ")); CON.print(nop_us * 1000UL / 2000); CON.println(F(" ns each (incl. loop)"));
  CON.print(F("alloc+free pair: ")); CON.print(pair_us / 500); CON.println(F(" us each"));
  return 0;
}
static int8_t cmd_buzzmute(uint8_t argc, char** argv) {
  if (argc != 2) { CON.println(F("usage: buzzmute 0|1")); return 1; }
  buzzer_test_mute(argv[1][0] == '1');
  CON.println(argv[1][0] == '1' ? F("buzzer muted (nothing is driven)") : F("buzzer live"));
  return 0;
}
static int8_t cmd_hang(uint8_t, char**) { CON.println(F("HANGING")); CON.flush(); for (;;) { } }   // watchdog test: never returns

static int8_t cmd_corrupt(uint8_t argc, char** argv) {
  uint16_t k;
  if (argc != 2 || !parse_u16(argv[1], &k) || k > 3) { CON.println(F("usage: corrupt 0-3")); return 1; }
  pool_test_corrupt((uint8_t)k);
  CON.println(F("pool corrupted on purpose (reboot to recover)"));
  return 0;
}
#endif

#if ADIOS_LANG
// ---- AdiScript: numbered lines edit the program (kept in EEPROM); `prog` lists, runs, clears.
bool commands_edit_line(const char* raw) {
  const char* p = raw;
  while (*p == ' ') p++;
  if (*p < '0' || *p > '9') return false;
  int8_t r = lang_edit(prog_store(), raw);
  if (r == ES_BADLINE) CON.println(F("BAD LINE NUMBER (1..65535)"));
  else if (r == ES_TOOLONG) { CON.print(F("LINE TOO LONG (max ")); CON.print(LANG_LINE_MAX); CON.println(')'); }
  else if (r == ES_FULL) CON.println(F("PROGRAM FULL"));
  return true;
}

static bool gen_prog(uint8_t i, Print& o, bool lcd) {
  char t[LANG_LINE_MAX + 1];
  uint16_t n = lang_get(prog_store(), i, t);
  if (!n) { if (i == 0) { o.print(F("NO PROGRAM")); return true; } return false; }
  o.print(n); o.print(' '); o.print(t);
  return true;
}

static int8_t cmd_prog(uint8_t argc, char** argv) {
  const char* sub = argc > 1 ? argv[1] : "list";
  if (!strcmp_P(sub, PSTR("new"))) { lang_clear(prog_store()); CON.println(FD(sd_6)); return 0; }
  if (!strcmp_P(sub, PSTR("stat"))) {
    CON.print(F("LINES ")); CON.println(lang_line_count(prog_store()));
    CON.print(F("BYTES ")); CON.print(lang_used(prog_store())); CON.print('/'); CON.println(prog_store()->size);
    return 0;
  }
  if (!strcmp_P(sub, PSTR("run"))) { char* a[2] = { (char*)"run", (char*)"prog" }; return cmd_run(2, a); }
  if (strcmp_P(sub, PSTR("list"))) { CON.println(F("usage: prog [list|new|stat|run]")); return 1; }
  hal_console_capture(false);                     // the LCD pages the listing itself, from the generator
  display_set_generator(gen_prog);
  for (uint8_t k = 0; gen_prog(k, CON, false); k++) CON.println();
  return 0;
}
#endif

#if ADIOS_VM
#include "commands_x.h"
#endif
#if ADIOS_CPU
#if ADIOS_CPUTRAIN
#include "commands_cpu.h"
#endif
#endif

#if ADIOS_ARCADE
// game dino [mute]: starts the game task; the keyboard and the LCD belong to it until Esc / Ctrl+C.
static int8_t cmd_game(uint8_t argc, char** argv) {
  if (argc < 2 || argc > 3 || strcmp_P(argv[1], PSTR("dino")) || (argc == 3 && strcmp_P(argv[2], PSTR("mute")))) {
    CON.println(F("usage: game dino [mute]"));
    return 1;
  }
  uint8_t pid;
  int8_t r = sched_create(TT_GAME, GAME_DINO, argc == 3 ? 1 : 0, hal_millis(), &pid);
  if (r != SCHED_OK) { print_sched_err(r, 0); return 1; }
  CON.println(F("DINO RUN: Space/Up jump, Esc quits"));
  return 0;
}
#endif

#if ADIOS_ARCADE
static int8_t cmd_anim(uint8_t argc, char** argv) {
  if (argc == 2 && !strcmp_P(argv[1], PSTR("list"))) {
    for (uint8_t i = 0; i < ANIM_COUNT; i++) { CON.println((const __FlashStringHelper*)anim_name(i)); }
    return 0;
  }
  if (argc == 2 && !strcmp_P(argv[1], PSTR("stop"))) {
    Tcb* t = sched_find_type(TT_ANIM);
    if (!t) { CON.println(F("NO ANIMATION")); return 1; }
    sched_kill(t->pid);
    CON.println(F("STOPPED"));
    return 0;
  }
  int8_t id = argc == 3 && !strcmp_P(argv[1], PSTR("play")) ? anim_find(argv[2]) : -1;
  if (id < 0) { CON.println(F("usage: anim list | play NAME | stop")); return 1; }
  if (sched_find_type(TT_ANIM)) { CON.println(F("STOP IT FIRST")); return 1; }
  uint8_t pid;
  int8_t r = sched_create(TT_ANIM, (uint16_t)id, 0, hal_millis(), &pid);
  if (r != SCHED_OK) { print_sched_err(r, 0); return 1; }
  CON.print(F("PID ")); CON.println(pid);
  return 0;
}
#endif

// -------------------------------------------------------------------- table
// Plain commands set `fn`; pageable listings set `gen` (fn = null, or fn used when arguments
// are given). `sh` is the text after "name:" of the compact LCD line shown by `help` (name + ':' + sh <= 15 characters).
struct Cmd { const char* name; CmdFn fn; const char* help; LineGen gen; const char* sh; };

#define DEFSTR(id, name, help, sh) \
  static const char n_##id[] PROGMEM = name; \
  static const char h_##id[] PROGMEM = help; \
  static const char s_##id[] PROGMEM = sh;

DEFSTR(help,    "help",    "list commands; help <cmd> for detail",             "commands")
DEFSTR(version, "version", "show version and build time",                      "build")
DEFSTR(about,   "about",   "about AdiOS",                                      "AdiOS")
DEFSTR(clear,   "clear",   "clear terminal",                                   "screen")
DEFSTR(uptime,  "uptime",  "time since boot",                                  "time up")
DEFSTR(sysinfo, "sysinfo", "hardware/firmware facts",                          "HW info")
DEFSTR(status,  "status",  "runtime state",                                    "state")
DEFSTR(mem,     "mem",     "SRAM accounting",                                  "RAM usage")
DEFSTR(reboot,  "reboot",  "watchdog reset",                                   "restart")
DEFSTR(led,     "led",     "led <red|green> <on|off|blink [ms]|heartbeat|auto>", "red/green")
#if ADIOS_BUZZER
DEFSTR(beep,    "beep",    "short beep",                                       "one beep")
DEFSTR(sound,   "sound",   "sound <on|off|tone|dc|test>; test = 440/880/1320 Hz then DC", "buzzer")
DEFSTR(alerts,  "alerts",  "alerts <on|off> (red pulse+beep on error)",        "on/off")
#endif
DEFSTR(lcd,     "lcd",     LCD_USAGE,                                          "text/clear")
#if ADIOS_POOLCMDS
DEFSTR(alloc,   "alloc",   "alloc SIZE: allocate pool memory (1-256 B), prints a handle", "get mem")
DEFSTR(free,    "free",    "free ID: release a handle you own",               "release")
DEFSTR(blocks,  "blocks",  "show the 8 pool blocks, owners and a structure check", "pool map")
#endif
#if ADIOS_MUSIC
DEFSTR(song,    "song",    "song [ID|list|play ID|stop|pause|resume|next|prev|status]; no argument opens the selector", "music")
#endif
DEFSTR(ps,      "ps",      "list all tasks (including ended ones)",           "tasks")
DEFSTR(jobs,    "jobs",    "list tasks that have not ended",                  "live tasks")
DEFSTR(run,     "run",     "run count [ms] | timer SEC | led red|green [ms]"
#if ADIOS_MUSIC
                                  " | song ID"
#endif
                                  ,"start task")
DEFSTR(kill,    "kill",    "kill PID|all: end a task (or all tasks) and free memory",        "end task")
DEFSTR(pause,   "pause",   "pause PID: stop scheduling a task",               "hold task")
DEFSTR(resume,  "resume",  "resume PID: continue a paused task",              "go on")
#if ADIOS_VM
DEFSTR(link,    "link",    "link [up|down|status]: laptop memory link (250000 baud, 9600 fallback)", "mem link")
#if ADIOS_XCMDS
DEFSTR(xalloc,  "xalloc",  "xalloc BYTES [z]: allocate external memory (z = zero it)", "ext mem")
DEFSTR(xfree,   "xfree",   "xfree H: release an external allocation",          "release")
DEFSTR(xls,     "xls",     "list external allocations",                        "ext allocs")
DEFSTR(xwrite,  "xwrite",  "xwrite H OFF BYTE..: write bytes (decimal or 0x)", "put bytes")
DEFSTR(xread,   "xread",   "xread H OFF LEN(1..64): hex dump",                 "get bytes")
DEFSTR(xsum,    "xsum",    "xsum H: CRC-16 of a whole allocation",             "checksum")
#endif
#if ADIOS_VMSTAT
DEFSTR(vmstat,  "vmstat",  "page-cache and link statistics", "cache")
#endif
#if ADIOS_XCMDS
DEFSTR(swap,    "swap",    "swap [sync|drop|reset|policy fifo|lru|frames 1..4]", "cache ctl")
#endif
#if ADIOS_XCMDS
DEFSTR(membench, "membench", "measure cache hit, miss and write speed over the link", "speed")
#endif
#endif
#if ADIOS_ARCADE
DEFSTR(game,    "game",    "game dino [mute]: Dino Run on the LCD (Space/Up jump, Enter restart, Esc quit)", "play on LCD")
#endif
#if ADIOS_ARCADE
DEFSTR(anim,    "anim",    "anim list | play NAME | stop: LCD animations (the keyboard stays with the shell)", "LCD animations")
#endif
#if ADIOS_LANG
DEFSTR(prog,    "prog",    "prog [list|new|stat|run]: AdiScript program; type 10 print 1 to add a line", "AdiScript")
#endif
#if ADIOS_CPU
#if ADIOS_CPUTRAIN
DEFSTR(cpu,     "cpu",     "cpu [regs|step [N]|reset [ADDR]|mem ADDR [LEN]]; run it with: run cpu [ADDR]", "AdiCPU-8")
#endif
#endif
#if ADIOS_DEBUG
DEFSTR(testout, "testout", "testout <0-99>: ring overflow test (debug build)", "ring")
DEFSTR(sys, "sys", "sys N [a b c]: raw syscall (debug build)", "debug")
DEFSTR(sysbench, "sysbench", "time 2000 syscalls (debug build)", "debug")
DEFSTR(buzzmute, "buzzmute", "buzzmute 0|1: run but drive no pin (debug build)", "debug")
DEFSTR(peek, "peek", "peek H OFF N: read pool bytes (debug build)", "debug")
DEFSTR(poke, "poke", "poke H OFF VAL: write a pool byte (debug build)", "debug")
DEFSTR(hang, "hang", "hang: loop forever; the 4 s watchdog must reboot (debug build)", "wdt test")
DEFSTR(corrupt, "corrupt", "corrupt 0-3: break the pool on purpose (debug build)", "debug")
DEFSTR(testwrap, "testwrap", "word-wrap test through the ring path (debug build)", "ring")
DEFSTR(testwrapg, "testwrapg", "word-wrap test through a generator (debug build)", "gen")
DEFSTR(lcdbench, "lcdbench", "time LCD writes (debug build)", "time")
#endif

static const Cmd cmds[] PROGMEM = {
  { n_help,    cmd_help,    h_help,    gen_help,    s_help    },
  { n_version, cmd_version, h_version, nullptr,     s_version },
  { n_about,   nullptr,     h_about,   gen_about,   s_about   },
  { n_clear,   cmd_clear,   h_clear,   nullptr,     s_clear   },
  { n_uptime,  cmd_uptime,  h_uptime,  nullptr,     s_uptime  },
  { n_sysinfo, nullptr,     h_sysinfo, gen_sysinfo, s_sysinfo },
  { n_status,  nullptr,     h_status,  gen_status,  s_status  },
  { n_mem,     nullptr,     h_mem,     gen_mem,     s_mem     },
  { n_reboot,  cmd_reboot,  h_reboot,  nullptr,     s_reboot  },
  { n_led,     cmd_led,     h_led,     nullptr,     s_led     },
#if ADIOS_BUZZER
  { n_beep,    cmd_beep,    h_beep,    nullptr,     s_beep    },
  { n_sound,   cmd_sound,   h_sound,   nullptr,     s_sound   },
  { n_alerts,  cmd_alerts,  h_alerts,  nullptr,     s_alerts  },
#endif
  { n_lcd,     cmd_lcd,     h_lcd,     nullptr,     s_lcd     },
#if ADIOS_POOLCMDS
  { n_alloc,   cmd_alloc,   h_alloc,   nullptr,     s_alloc   },
  { n_free,    cmd_free,    h_free,    nullptr,     s_free    },
  { n_blocks,  nullptr,     h_blocks,  gen_blocks,  s_blocks  },
#endif
#if ADIOS_MUSIC
  { n_song,    cmd_song,    h_song,    nullptr,     s_song    },
#endif
  { n_ps,      nullptr,     h_ps,      gen_ps,      s_ps      },
  { n_jobs,    nullptr,     h_jobs,    gen_jobs,    s_jobs    },
  { n_run,     cmd_run,     h_run,     nullptr,     s_run     },
  { n_kill,    cmd_kill,    h_kill,    nullptr,     s_kill    },
  { n_pause,   cmd_pause,   h_pause,   nullptr,     s_pause   },
  { n_resume,  cmd_resume,  h_resume,  nullptr,     s_resume  },
#if ADIOS_VM
  { n_link,    cmd_link,    h_link,    nullptr,     s_link    },
#if ADIOS_XCMDS
  { n_xalloc,  cmd_xalloc,  h_xalloc,  nullptr,     s_xalloc  },
  { n_xfree,   cmd_xfree,   h_xfree,   nullptr,     s_xfree   },
  { n_xls,     nullptr,     h_xls,     gen_xls,     s_xls     },
  { n_xwrite,  cmd_xwrite,  h_xwrite,  nullptr,     s_xwrite  },
  { n_xread,   cmd_xread,   h_xread,   nullptr,     s_xread   },
  { n_xsum,    cmd_xsum,    h_xsum,    nullptr,     s_xsum    },
#endif
#if ADIOS_VMSTAT
  { n_vmstat,  nullptr,     h_vmstat,  gen_vmstat,  s_vmstat  },
#endif
#if ADIOS_XCMDS
  { n_swap,    cmd_swap,    h_swap,    nullptr,     s_swap    },
#endif
#if ADIOS_XCMDS
  { n_membench, cmd_membench, h_membench, nullptr,  s_membench },
#endif
#endif
#if ADIOS_ARCADE
  { n_game,    cmd_game,    h_game,    nullptr,     s_game    },
#endif
#if ADIOS_ARCADE
  { n_anim,    cmd_anim,    h_anim,    nullptr,     s_anim    },
#endif
#if ADIOS_LANG
  { n_prog,    cmd_prog,    h_prog,    nullptr,     s_prog    },
#endif
#if ADIOS_CPU
#if ADIOS_CPUTRAIN
  { n_cpu,     cmd_cpu,     h_cpu,     nullptr,     s_cpu     },
#endif
#endif
#if ADIOS_DEBUG
  { n_testout, cmd_testout, h_testout, nullptr,     s_testout },
  { n_sys,     cmd_sys,     h_sys,     nullptr,     s_sys     },
  { n_sysbench, cmd_sysbench, h_sysbench, nullptr,  s_sysbench },
  { n_buzzmute, cmd_buzzmute, h_buzzmute, nullptr,  s_buzzmute },
  { n_peek,    cmd_peek,    h_peek,    nullptr,     s_peek    },
  { n_poke,    cmd_poke,    h_poke,    nullptr,     s_poke    },
  { n_corrupt, cmd_corrupt, h_corrupt, nullptr,     s_corrupt },
  { n_hang,    cmd_hang,    h_hang,    nullptr,     s_hang    },
  { n_testwrap, cmd_testwrap, h_testwrap, nullptr,  s_testwrap },
  { n_testwrapg, nullptr,   h_testwrapg, gen_wraptest, s_testwrapg },
  { n_lcdbench, cmd_lcdbench, h_lcdbench, nullptr,   s_lcdbench },
#endif
};
#define NCMDS (sizeof(cmds) / sizeof(cmds[0]))

#if ADIOS_VM
// "usage: " + the command's own help text (already in flash): no separate usage strings.
static int8_t usage(const char* name) {
  for (uint8_t i = 0; i < NCMDS; i++)
    if (strcmp_P(name, (const char*)pgm_read_word(&cmds[i].name)) == 0) {
      CON.print(FD(sd_13));
      CON.println((const __FlashStringHelper*)pgm_read_word(&cmds[i].help));
      break;
    }
  return 1;
}
#endif

// Compact form for the LCD ("name:what"); full form with usage on serial.
static bool gen_help(uint8_t i, Print& o, bool lcd) {
  if (i >= NCMDS) return false;
  if (lcd) {                                                   // "name:what", the name is not stored twice
    o.print((const __FlashStringHelper*)pgm_read_word(&cmds[i].name)); o.print(':');
    o.print((const __FlashStringHelper*)pgm_read_word(&cmds[i].sh)); return true;
  }
  o.print(F("  "));
  const char* nm = (const char*)pgm_read_word(&cmds[i].name);
  o.print((const __FlashStringHelper*)nm);
  uint8_t k = strlen_P(nm);
  for (; k < 8; k++) o.print(' ');
  if (strlen_P(nm) >= 8) o.print(' ');
  o.print((const __FlashStringHelper*)pgm_read_word(&cmds[i].help));
  return true;
}

// help <cmd>: one detailed line for a single command.
static int8_t cmd_help(uint8_t argc, char** argv) {
  if (argc < 2) return 0;
  for (uint8_t i = 0; i < NCMDS; i++) {
    if (strcmp_P(argv[1], (const char*)pgm_read_word(&cmds[i].name)) == 0) {
      CON.println((const __FlashStringHelper*)pgm_read_word(&cmds[i].help));
      return 0;
    }
  }
  CON.print(F("NO HELP: "));
  CON.println(argv[1]);
  return 1;
}

int8_t commands_dispatch(uint8_t argc, char** argv) {
  for (uint8_t i = 0; i < NCMDS; i++) {
    const char* nm = (const char*)pgm_read_word(&cmds[i].name);
    if (strcmp_P(argv[0], nm) != 0) continue;

    CmdFn fn = (CmdFn)pgm_read_word(&cmds[i].fn);
    LineGen g = (LineGen)pgm_read_word(&cmds[i].gen);
    if (g && (!fn || argc == 1)) {
      // Serial gets the whole (long-form) listing now. The LCD does NOT copy it: it keeps
      // the generator and re-runs it, in compact form, as the user scrolls.
      hal_console_capture(false);
      take_snapshot(g);
      display_set_generator(g);
      for (uint8_t k = 0; g(k, CON, false); k++) CON.println();
      return 0;
    }
    return fn(argc, argv);
  }
  return CMD_UNKNOWN;
}
