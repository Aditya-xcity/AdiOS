#include "tasks.h"
#include "sched.h"
#include "pool.h"
#include "syscall.h"
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../shell/shell.h"
#include "../utils/pgm_compat.h"
#if ADIOS_MUSIC
#include "music.h"
#endif
#if ADIOS_LANG
#include "lang.h"
#include "../drivers/display.h"
#endif
#if ADIOS_GFX
#include "../drivers/display.h"
#endif
#if ADIOS_ARCADE
#include "arcade.h"
#include "anim.h"
#endif
#if ADIOS_CPU
#include "cpu.h"
#include "vm.h"
#include "xmem.h"
#endif

// ---------------------------------------------------------------- COUNT
// u[0] = pool handle (4-byte counter), u[1..2] = period in ms.
static uint16_t count_period(const Tcb* t) { return (uint16_t)(t->u[1] | (t->u[2] << 8)); }

static int8_t count_start(Tcb* t, uint16_t a, uint16_t, uint32_t now) {
  uint16_t per = a ? a : 1000;
  if (per < 100 || per > 60000) return SCHED_E_ARG;
  int16_t h = sys_alloc(4);                       // charged to this task: freed whenever it ends
  if (h < 0) return SCHED_E_NOMEM;
  t->u[0] = (uint8_t)h; t->u[1] = (uint8_t)per; t->u[2] = (uint8_t)(per >> 8);
  sched_sleep(t, per, now);
  return SCHED_OK;
}

static void count_run(Tcb* t, uint32_t now) {
  uint32_t v = 0;
  pool_read(t->pid, t->u[0], 0, (uint8_t*)&v, 4);
  v++;
  pool_write(t->pid, t->u[0], 0, (const uint8_t*)&v, 4);
  sched_sleep_periodic(t, now, count_period(t));
}

static uint32_t count_info(const Tcb* t) {
  uint32_t v = 0;
  pool_read(t->pid, t->u[0], 0, (uint8_t*)&v, 4);
  return v;
}

// ---------------------------------------------------------------- TIMER
// u[0..1] = seconds remaining.
static int8_t timer_start(Tcb* t, uint16_t a, uint16_t, uint32_t now) {
  if (a == 0) return SCHED_E_ARG;
  t->u[0] = (uint8_t)a; t->u[1] = (uint8_t)(a >> 8);
  sched_sleep(t, 1000, now);
  return SCHED_OK;
}

static uint32_t timer_info(const Tcb* t) { return (uint16_t)(t->u[0] | (t->u[1] << 8)); }

static void timer_run(Tcb* t, uint32_t now) {
  uint16_t left = (uint16_t)timer_info(t);
  if (left) left--;
  t->u[0] = (uint8_t)left; t->u[1] = (uint8_t)(left >> 8);
  if (left == 0) {
    sys_notify(NOTE_TIMER_DONE);
    sys_exit();
  } else {
    sched_sleep_periodic(t, now, 1000);
  }
}

// ---------------------------------------------------------------- LED
// u[0] = led id, u[1..2] = period ms, u[3] bit0 = was on before, bit1 = current phase.
static int8_t led_start(Tcb* t, uint16_t a, uint16_t b, uint32_t now) {
  uint16_t per = b ? b : 500;
  if (a > 1 || per < 50 || per > 5000) return SCHED_E_ARG;
  t->u[0] = (uint8_t)a; t->u[1] = (uint8_t)per; t->u[2] = (uint8_t)(per >> 8);
  t->u[3] = (led_mode((uint8_t)a) == LED_ON) ? 1 : 0;      // only "steady on" is restored as on
  sched_sleep(t, 0, now);                                  // first toggle immediately
  return SCHED_OK;
}

static void led_run(Tcb* t, uint32_t now) {
  t->u[3] ^= 2;
  sys_led(t->u[0], (t->u[3] & 2) ? LED_ON : LED_OFF, 0);
  sched_sleep_periodic(t, now, (uint16_t)(t->u[1] | (t->u[2] << 8)));
}

static void led_stop(Tcb* t) { sys_led(t->u[0], (t->u[3] & 1) ? LED_ON : LED_OFF, 0); }
static uint32_t led_info(const Tcb* t) { return t->u[0]; }


#if ADIOS_LANG
// ---------------------------------------------------------------- PROG (AdiScript)
// u[0] = pool handle of the LangRun state (task-owned: freed whenever the task ends).
static uint8_t eep_rd(uint16_t a) { uint8_t v = 0xFF; hal_eeprom_read(a, &v); return v; }
static void    eep_wr(uint16_t a, uint8_t v) { hal_eeprom_update(a, v); }     // writes only if the byte changes
const LangStore* prog_store(void) {
  static LangStore st;
  if (!st.size) { st.size = hal_eeprom_size() - EEPROM_RESERVED; st.rd = eep_rd; st.wr = eep_wr; }
  return &st;
}

static uint16_t rng = 0xACE1;
static void     env_print(void*, const char* t, uint8_t n) { shell_task_print(t, n); }
static void     env_led(void*, uint8_t led, bool on) { sys_led(led, on ? 1 : 0, 0); }
static void     env_lcd(void*, const char* t) { display_show_message(t); }
static uint16_t env_rnd(void*) { rng ^= rng << 7; rng ^= rng >> 9; rng ^= rng << 8; return rng; }

static LangRun* prog_state(const Tcb* t) { return (LangRun*)pool_data(t->pid, t->u[0], sizeof(LangRun)); }

static int8_t prog_start(Tcb* t, uint16_t, uint16_t, uint32_t) {
  if (!lang_line_count(prog_store())) return SCHED_E_ARG;
  int16_t h = sys_alloc(sizeof(LangRun));
  if (h < 0) return SCHED_E_NOMEM;
  t->u[0] = (uint8_t)h;
  lang_start(prog_state(t), prog_store());
  rng ^= (uint16_t)hal_micros();
  if (!rng) rng = 0xACE1;
  return SCHED_OK;
}

static void prog_run(Tcb* t, uint32_t now) {
  LangRun* r = prog_state(t);
  LangEnv env = { prog_store(), env_print, env_led, env_lcd, env_rnd, 0 };
  for (uint8_t i = 0; i < 12; i++) {                       // a few lines per callback: bounded work, other tasks and the shell keep running
    if (!shell_task_can_print(LANG_PRINT_MAX)) return;       // never block on a full UART ring: the line stays ready, try again next turn
    uint8_t k = lang_step(r, &env);
    if (k == LR_RUN) continue;
    if (k == LR_SLEEP) { sched_sleep(t, r->sleep_ms, now); return; }
    if (k == LR_ERROR) {
      char b[40]; uint8_t n = lang_error_text(r->err, b);
      b[n++] = ' '; b[n++] = 'A'; b[n++] = 'T'; b[n++] = ' ';
      uint16_t ln = r->cur_line; char d[5]; uint8_t m = 0;
      do { d[m++] = (char)('0' + ln % 10); ln /= 10; } while (ln);
      while (m) b[n++] = d[--m];
      shell_task_print(b, n);
    } else {
      sys_notify(NOTE_PROG_DONE);
    }
    sys_exit();
    return;
  }
}

static uint32_t prog_info(const Tcb* t) { const LangRun* r = prog_state(t); return r ? r->cur_line : 0; }
static const char n_prog[] PROGMEM = "PROG";
#endif


#if ADIOS_CPU
// ---------------------------------------------------------------- CPU (AdiCPU-8)
// u[0] = pool handle of { CpuState, output line } (task-owned).
struct CpuTask {
  CpuState cpu; char line[28]; uint8_t n;
#if ADIOS_GFX
  uint8_t cursor, gslot, gpos, kh, kt, pend, keys[8];          // application ports: LCD cursor, glyph being defined, key ring, flush state
#endif
};
#if ADIOS_GFX
static_assert(sizeof(CpuTask) <= 64, "the CPU task must fit two pool blocks so that six cache frames fit beside it");
#if ADIOS_APPSTATS
// measurements printed at Esc (statics: the task block must stay small)
static uint32_t st_t0, st_key_ms, st_lat_sum;
static uint16_t st_flushes, st_lat_n, st_lat_max;
#endif
#endif
#if ADIOS_GFX
static uint8_t cpu_pid, cpu_h;
static uint8_t cpu_gfx;                                       // 0 = the program has not touched the LCD, 1 = it owns it, 2 = refused (someone else has it)
static const uint16_t note_hz[12] PROGMEM = { 262, 277, 294, 311, 330, 349, 370, 392, 415, 440, 466, 494 };
#endif
static CpuTask* cpu_task(const Tcb* t) { return (CpuTask*)pool_data(t->pid, t->u[0], sizeof(CpuTask)); }

static bool    cpu_rd(void*, uint16_t a, uint8_t* v) { return vm_read(a, v, 1) == VM_OK; }
static bool    cpu_wr(void*, uint16_t a, uint8_t v) { return vm_write(a, &v, 1) == VM_OK; }
static uint8_t cpu_in(void* ctx, uint8_t p) {
#if ADIOS_GFX
  if (p == 2) {                                                // next key (0 = none)
    CpuTask* c = (CpuTask*)ctx;
    if (c->kh == c->kt) return 0;
    uint8_t k = c->keys[c->kt]; c->kt = (uint8_t)((c->kt + 1) & 7); return k;
  }
#else
  (void)ctx;
#endif
  return p == 0 ? (uint8_t)(hal_millis() >> 2) : (uint8_t)hal_micros();
}
static void    cpu_flush(CpuTask* c) { if (c->n) { shell_task_print(c->line, c->n); c->n = 0; } }
#if ADIOS_GFX
// Ports 5..10 (docs/GRAPHICS.md): the program draws through the cell buffer of the display module and the LCD is flushed on request.
static void cpu_gfx_port(CpuTask* c, uint8_t p, uint8_t v) {
  if (cpu_gfx != 1) {
    if (cpu_gfx == 2 || !gfx_begin()) { cpu_gfx = 2; return; }
    cpu_gfx = 1; c->cursor = 0;
  }
  switch (p) {
    case 5: if (v < 32) c->cursor = v; break;
    case 6: gfx_cell((uint8_t)(c->cursor & 15), (uint8_t)(c->cursor >> 4), v); c->cursor = (uint8_t)((c->cursor + 1) & 31); break;
    case 7:
      c->pend = 1;                                              // the LCD rows are flushed by the task, one per scheduler turn (see cpu_run)
#if ADIOS_APPSTATS
      st_flushes++;
      if (st_key_ms) { uint16_t l = (uint16_t)(hal_millis() - st_key_ms); st_key_ms = 0; st_lat_sum += l; st_lat_n++; if (l > st_lat_max) st_lat_max = l; }   // key -> LCD latency
#endif
      break;
    case 8:
      if (v & 0x80) { c->gslot = v & 7; c->gpos = 0; }
      else if (c->gpos < 8) hal_lcd_glyph_row(c->gslot, c->gpos++, v);          // one pixel row per OUT: no buffer, and the upload cost is spread out
      break;
#if ADIOS_BUZZER
    case 9: if (v > 30) v = 0; sys_tone(v ? (uint16_t)(pgm_read_word(&note_hz[(v - 1) % 12]) << ((v - 1) / 12)) : 0); break;
#endif
    case 10: gfx_clear(); c->cursor = 0; break;
  }
}
#endif

static void    cpu_out(void* ctx, uint8_t p, uint8_t v) {
  CpuTask* c = (CpuTask*)ctx;
#if ADIOS_GFX
  if (p >= 5 && p <= 10) { cpu_gfx_port(c, p, v); return; }
#endif
  if (p == 0) {
    if (v == 10) cpu_flush(c);
    else if (v >= 32 && v < 127) { if (c->n >= sizeof(c->line)) cpu_flush(c); c->line[c->n++] = (char)v; }
  } else if (p == 1) {
    char d[3]; uint8_t k = 0;
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    if (c->n + k >= sizeof(c->line)) cpu_flush(c);
    while (k) c->line[c->n++] = d[--k];
    cpu_flush(c);
  } else if (p == 2 || p == 3) sys_led(p - 2, v ? 1 : 0, 0);
}

static int8_t cpu_start(Tcb* t, uint16_t a, uint16_t, uint32_t) {
  if (!xmem_linked()) return SCHED_E_OFF;
#if ADIOS_GFX
  if (cpu_pid) return SCHED_E_BUSY;                            // one application at a time (it may own the LCD and the keyboard)
#endif
  int16_t h = sys_alloc(sizeof(CpuTask));
  if (h < 0) return SCHED_E_NOMEM;
  vm_drop_clean();                                          // fetch the program afresh: the peripheral's image may have changed
  t->u[0] = (uint8_t)h;
  CpuTask* c = cpu_task(t);
  sched_allow_slow(t);                                         // its page misses wait for the PC: bounded by the link timeout, not by 20 ms
  cpu_reset(&c->cpu, a ? a : 0x0100);
#if ADIOS_GFX
  c->kh = c->kt = c->pend = 0; c->gpos = 0xFF; c->cursor = 0;
#if ADIOS_APPSTATS
  st_t0 = hal_millis(); st_key_ms = st_lat_sum = 0; st_flushes = st_lat_n = st_lat_max = 0;
  vm_reset_stats();
#endif
  cpu_pid = t->pid; cpu_h = (uint8_t)h; cpu_gfx = 0;
#endif
  return SCHED_OK;
}

static void cpu_hex(char* b, uint8_t* n, uint16_t v, uint8_t digits) {
  for (uint8_t i = digits; i; i--) { uint8_t x = (v >> (4 * (i - 1))) & 15; b[(*n)++] = (char)(x < 10 ? '0' + x : 'A' + x - 10); }
}

// The end-of-run message (HALTED / MEM FAULT / BAD OP @pc): its own function, so that its 24-byte buffer is not part of the frame that
// is live while the CPU steps (the page-miss call chain below cpu_run is the deepest in the firmware).
static void __attribute__((noinline)) cpu_finish(CpuTask* c, uint8_t r) {
  cpu_flush(c);
  char b[24]; uint8_t n = 0;
  if (r == CR_HALT) { b[n++] = 'H'; b[n++] = 'A'; b[n++] = 'L'; b[n++] = 'T'; b[n++] = 'E'; b[n++] = 'D'; }
  else {
    const char* w = r == CR_FAULT ? "MEM FAULT" : "BAD OP";
    while (*w) b[n++] = *w++;
  }
  b[n++] = ' '; b[n++] = '@'; cpu_hex(b, &n, c->cpu.pc, 4);
  shell_task_print(b, n);
  sys_exit();
}

static void cpu_run(Tcb* t, uint32_t now) {
  CpuTask* c = cpu_task(t);
  CpuEnv env = { cpu_rd, cpu_wr, cpu_out, cpu_in, c };
#if ADIOS_GFX
  if (c->pend) { gfx_flush_row((uint8_t)(c->pend - 1)); c->pend = c->pend == 1 ? 2 : 0; return; }   // half a repaint per turn: a callback stays well under 20 ms
#endif
  uint32_t t0 = hal_micros();
  for (uint8_t i = 0; i < 64 && (uint32_t)(hal_micros() - t0) < 3000UL; i++) {
#if ADIOS_GFX
    if (c->pend) return;                                        // the program asked for a flush: do it next turn
#endif      // time-boxed: a cache miss costs milliseconds
    if (!xmem_linked()) { shell_task_print("LINK DOWN", 9); sys_exit(); return; }
    if (!shell_task_can_print(36)) return;
    uint8_t r = cpu_step(&c->cpu, &env);
    if (r == CR_OK) {
      if (c->cpu.sleep_ms) { uint16_t ms = c->cpu.sleep_ms; c->cpu.sleep_ms = 0; sched_sleep(t, ms, now); return; }
      continue;
    }
    cpu_finish(c, r);
    return;
  }
}

// The program is over: write its modified pages back to the laptop and forget the cached ones, so the next program (or a program image
// the PC changes meanwhile) never meets stale or half-written pages of this one.
static void cpu_stop(Tcb* t) {
  xmem_request_sync();                                         // done by the main loop, not here: this may be called from a key handler deep in the stack
#if ADIOS_GFX
  if (cpu_gfx == 1) gfx_end();                                 // the shell gets the LCD and the keyboard back
#if ADIOS_BUZZER
  buzzer_release(t->pid);
#endif
  cpu_gfx = 0; cpu_pid = 0;
#endif
  (void)t;
}
static uint32_t cpu_info(const Tcb* t) { const CpuTask* c = cpu_task(t); return c ? c->cpu.pc : 0; }
static const char n_cpu[] PROGMEM = "CPU";
#endif

// ---------------------------------------------------------------- table
static const char n_count[] PROGMEM = "COUNT";
static const char n_timer[] PROGMEM = "TIMER";
static const char n_led[]   PROGMEM = "LED";
#if ADIOS_MUSIC
static const char n_song[]  PROGMEM = "SONG";
#endif

#if ADIOS_ARCADE
static const char n_game[] PROGMEM = "GAME";
static const char n_anim[] PROGMEM = "ANIM";
#endif

static const TaskOps task_ops[TT_NTYPES] PROGMEM = {
  { count_run, count_start, nullptr,  nullptr, nullptr, count_info, n_count },
  { timer_run, timer_start, nullptr,  nullptr, nullptr, timer_info, n_timer },
  { led_run,   led_start,   led_stop, nullptr, nullptr, led_info,   n_led   },
#if ADIOS_MUSIC
  { music_run, music_start, music_stop_hook, music_pause, music_resume, music_info, n_song },
#endif
#if ADIOS_LANG
  { prog_run,  prog_start,  nullptr,  nullptr, nullptr, prog_info, n_prog },
#endif
#if ADIOS_ARCADE
  { arcade_run, arcade_start, arcade_stop, nullptr, nullptr, arcade_info, n_game },
  { anim_run,   anim_start,   anim_stop,   nullptr, nullptr, anim_info,   n_anim },
#endif
#if ADIOS_CPU
  { cpu_run,   cpu_start,   cpu_stop, nullptr, nullptr, cpu_info,  n_cpu },
#endif
};

void tasks_init(void) { sched_init(task_ops, TT_NTYPES); }

#if ADIOS_GFX
#if ADIOS_CPU && ADIOS_APPSTATS
// Measurements of the run that is ending (two console lines): "I instructions F flushes T ms" and "H hits M misses L samples sum_ms max_ms",
// where L is the latency from a key's arrival at the shell to the LCD flush that followed it.
static void put_num(char* b, uint8_t* n, uint32_t v) { char d[10]; uint8_t k = 0; do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) b[(*n)++] = d[--k]; }
static void put_str(char* b, uint8_t* n, const char* s) { while (*s) b[(*n)++] = *s++; }
static void app_report(void) {
  CpuTask* c = cpu_pid ? (CpuTask*)pool_data(cpu_pid, cpu_h, sizeof(CpuTask)) : 0;
  if (!c) return;
  VmStats vs; vm_stats(&vs);
  char b[40]; uint8_t n = 0;
  put_str(b, &n, "I "); put_num(b, &n, c->cpu.count); put_str(b, &n, " F "); put_num(b, &n, st_flushes);
  put_str(b, &n, " T "); put_num(b, &n, hal_millis() - st_t0);
  shell_task_print(b, n);
  n = 0;
  put_str(b, &n, "H "); put_num(b, &n, vs.hits); put_str(b, &n, " M "); put_num(b, &n, vs.faults);
  put_str(b, &n, " L "); put_num(b, &n, st_lat_n); put_str(b, &n, " "); put_num(b, &n, st_lat_sum); put_str(b, &n, " "); put_num(b, &n, st_lat_max);   // samples, sum of ms (avg = sum / samples), max ms
  shell_task_print(b, n);
}
#endif
// Keyboard ownership: a game task or a CPU program that has taken the LCD gets every key; Esc / Ctrl+C always end it.
bool app_keys_active(void) {
#if ADIOS_ARCADE
  if (arcade_active()) return true;
#endif
#if ADIOS_CPU
  if (cpu_gfx == 1) return true;
#endif
  return false;
}

void app_key(uint8_t k) {
#if ADIOS_ARCADE
  if (arcade_active()) { arcade_key(k); return; }
#endif
#if ADIOS_CPU
  if (k == K_ESC || k == K_CTRL_C) {
#if ADIOS_APPSTATS
    app_report();
#endif
    uint8_t pid = cpu_pid; sched_kill(pid); shell_notify(pid, NOTE_GAME_DONE); return; }
  CpuTask* c = cpu_pid ? (CpuTask*)pool_data(cpu_pid, cpu_h, sizeof(CpuTask)) : 0;
  if (!c) return;
  uint8_t n = (uint8_t)((c->kh + 1) & 7);
  if (n != c->kt) { c->keys[c->kh] = k; c->kh = n;
#if ADIOS_APPSTATS
    st_key_ms = hal_millis();
#endif
  }   // ring full: the key is dropped
#endif
}
#endif
