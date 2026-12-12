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

// ---------------------------------------------------------------- table
static const char n_count[] PROGMEM = "COUNT";
static const char n_timer[] PROGMEM = "TIMER";
static const char n_led[]   PROGMEM = "LED";
#if ADIOS_MUSIC
static const char n_song[]  PROGMEM = "SONG";
#endif

static const TaskOps task_ops[TT_NTYPES] PROGMEM = {
  { count_run, count_start, nullptr,  nullptr, nullptr, count_info, n_count },
  { timer_run, timer_start, nullptr,  nullptr, nullptr, timer_info, n_timer },
  { led_run,   led_start,   led_stop, nullptr, nullptr, led_info,   n_led   },
#if ADIOS_MUSIC
  { music_run, music_start, music_stop_hook, music_pause, music_resume, music_info, n_song },
#endif
};

void tasks_init(void) { sched_init(task_ops, TT_NTYPES); }
