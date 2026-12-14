#include "sched.h"
#include "pool.h"
#include "../utils/pgm_compat.h"
#include <string.h>

#define F_SLOW    0x02          // callback may wait on the link: long overrun limit
#define F_WASWAIT 0x01          // was WAITING when paused: resume keeps the deadline

static const TaskOps* ops;
static uint8_t n_types;
static Tcb tcb[SCHED_SLOTS];
static Tcb* cur;
static uint8_t last = SCHED_SLOTS - 1;
static uint8_t next_pid = 1;
static SchedStats stats;
static uint32_t last_poll_ms;

#define OP_FN(i, f, T) PGM_PTR(T, &ops[i].f)

static inline bool reached(uint32_t now, uint32_t deadline) {
  return (int32_t)(now - deadline) >= 0;                 // rollover-safe for intervals < 2^31 ms
}

void sched_init(const TaskOps* o, uint8_t n) {
  ops = o; n_types = n;
  memset(tcb, 0, sizeof(tcb));
  memset(&stats, 0, sizeof(stats)); last_poll_ms = 0;
  cur = 0; last = SCHED_SLOTS - 1; next_pid = 1;
}

static bool pid_used(uint8_t pid) {
  for (uint8_t i = 0; i < SCHED_SLOTS; i++) if (tcb[i].pid == pid) return true;
  return false;
}

static uint8_t new_pid(void) {
  for (uint8_t k = 0; k < SCHED_MAX_PID; k++) {
    uint8_t p = next_pid;
    next_pid = (uint8_t)(next_pid % SCHED_MAX_PID + 1);
    if (!pid_used(p)) return p;
  }
  return 0;                                              // cannot happen with 4 slots and 14 pids
}

static void terminate(Tcb* t) {
  if (t->state == TS_NONE || t->state == TS_TERMINATED) return;
  void (*stop)(Tcb*) = OP_FN(t->type, stop, void (*)(Tcb*));
  if (stop) stop(t);
  pool_free_owner(t->pid);                               // task-owned memory always goes back
  t->state = TS_TERMINATED;
}

int8_t sched_create(uint8_t type, uint16_t a, uint16_t b, uint32_t now, uint8_t* pid_out) {
  if (type >= n_types) return SCHED_E_TYPE;
  Tcb* t = 0;
  for (uint8_t i = 0; i < SCHED_SLOTS && !t; i++) if (tcb[i].pid == 0) t = &tcb[i];
  for (uint8_t i = 0; i < SCHED_SLOTS && !t; i++) if (tcb[i].state == TS_TERMINATED) t = &tcb[i];   // reuse a finished one
  if (!t) return SCHED_E_SLOT;
  t->pid = 0;                                            // free the slot before choosing a pid
  uint8_t pid = new_pid();
  memset(t, 0, sizeof(*t));
  t->pid = pid; t->type = type; t->state = TS_READY; t->wake = now;
  Tcb* saved = cur;
  cur = t;                                               // services used by start() are charged to the new task
  int8_t (*start)(Tcb*, uint16_t, uint16_t, uint32_t) = OP_FN(type, start, int8_t (*)(Tcb*, uint16_t, uint16_t, uint32_t));
  int8_t r = start ? start(t, a, b, now) : (int8_t)SCHED_OK;
  cur = saved;
  if (r != SCHED_OK) {
    pool_free_owner(pid);
    memset(t, 0, sizeof(*t));
    next_pid = pid;                                      // the pid was never used: hand it out again
    return r;
  }
  stats.created++;
  *pid_out = pid;
  return SCHED_OK;
}

bool sched_poll(uint32_t now, uint32_t (*clock_us)(void)) {
  if (last_poll_ms) { uint32_t g = now - last_poll_ms; if (g > 65535UL) g = 65535UL; if (g > stats.max_gap_ms) stats.max_gap_ms = (uint16_t)g; }
  last_poll_ms = now ? now : 1;
  for (uint8_t k = 1; k <= SCHED_SLOTS; k++) {
    uint8_t i = (uint8_t)((last + k) % SCHED_SLOTS);     // round robin: start after the task that ran last
    Tcb* t = &tcb[i];
    if (!t->pid) continue;
    if (t->state == TS_WAITING) {
      if (!reached(now, t->wake)) continue;
      t->state = TS_READY;
    }
    if (t->state != TS_READY) continue;                  // PAUSED / TERMINATED never run

    last = i;
    t->state = TS_RUNNING;
    cur = t;
    uint32_t t0 = clock_us ? clock_us() : 0;
    OP_FN(t->type, run, void (*)(Tcb*, uint32_t))(t, now);
    uint32_t dt = clock_us ? (uint32_t)(clock_us() - t0) : 0;
    cur = 0;
    if (t->state == TS_RUNNING) t->state = TS_READY;     // yielded
    t->runs++;
    uint16_t d16 = dt > 65535UL ? 65535 : (uint16_t)dt;
    if (d16 > t->max_us) t->max_us = d16;
    if (d16 > stats.max_run_us) stats.max_run_us = d16;
    if (clock_us && dt > ((t->flags & F_SLOW) ? SCHED_OVERRUN_SLOW_US : SCHED_OVERRUN_US)) {             // cannot be preempted, but it will not run again
      if (stats.overruns != 255) stats.overruns++;
      terminate(t);
    }
    return true;
  }
  return false;
}

static Tcb* find(uint8_t pid) {
  if (!pid) return 0;
  for (uint8_t i = 0; i < SCHED_SLOTS; i++) if (tcb[i].pid == pid) return &tcb[i];
  return 0;
}

int8_t sched_kill(uint8_t pid) {
  Tcb* t = find(pid);
  if (!t) return SCHED_E_NOTASK;
  if (t->state == TS_TERMINATED) return SCHED_E_STATE;
  terminate(t);
  return SCHED_OK;
}

int8_t sched_pause(uint8_t pid) {
  Tcb* t = find(pid);
  if (!t) return SCHED_E_NOTASK;
  if (t->state != TS_READY && t->state != TS_WAITING) return SCHED_E_STATE;
  if (t->state == TS_WAITING) t->flags |= F_WASWAIT; else t->flags &= (uint8_t)~F_WASWAIT;
  t->state = TS_PAUSED;
  void (*pause)(Tcb*) = OP_FN(t->type, pause, void (*)(Tcb*));
  if (pause) pause(t);
  return SCHED_OK;
}

int8_t sched_resume(uint8_t pid, uint32_t now) {
  Tcb* t = find(pid);
  if (!t) return SCHED_E_NOTASK;
  if (t->state != TS_PAUSED) return SCHED_E_STATE;
  t->state = (t->flags & F_WASWAIT) ? TS_WAITING : TS_READY;   // a sleeping task keeps its deadline
  t->flags &= (uint8_t)~F_WASWAIT;
  void (*resume)(Tcb*, uint32_t) = OP_FN(t->type, resume, void (*)(Tcb*, uint32_t));
  if (resume) resume(t, now);
  return SCHED_OK;
}

void sched_shutdown(void) {
  for (uint8_t i = 0; i < SCHED_SLOTS; i++) if (tcb[i].pid) terminate(&tcb[i]);
}

Tcb* sched_current(void) { return cur; }

void sched_sleep(Tcb* t, uint16_t ms, uint32_t now) {
  t->wake = now + ms;
  t->state = TS_WAITING;
}

void sched_sleep_periodic(Tcb* t, uint32_t now, uint16_t period_ms) {
  uint32_t next = t->wake + period_ms;                   // keep the original phase ...
  if (reached(now, next)) next = now + period_ms;        // ... unless we are late: never burst to catch up
  t->wake = next;
  t->state = TS_WAITING;
}

void sched_allow_slow(Tcb* t) { t->flags |= F_SLOW; }

void sched_exit(Tcb* t) { terminate(t); }

uint8_t sched_live(void) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < SCHED_SLOTS; i++) if (tcb[i].pid && tcb[i].state != TS_TERMINATED) n++;
  return n;
}

Tcb* sched_find_type(uint8_t type) {
  for (uint8_t i = 0; i < SCHED_SLOTS; i++)
    if (tcb[i].pid && tcb[i].type == type && tcb[i].state != TS_TERMINATED) return &tcb[i];
  return 0;
}

const char* sched_type_name(uint8_t type) {
  return type < n_types ? PGM_PTR(const char*, &ops[type].name) : 0;
}

void sched_snapshot(SchedEntry out[SCHED_SLOTS]) {
  for (uint8_t i = 0; i < SCHED_SLOTS; i++) {
    const Tcb* t = &tcb[i];
    out[i].pid = t->pid; out[i].state = t->state; out[i].type = t->type;
    uint32_t (*info)(const Tcb*) = t->pid ? OP_FN(t->type, info, uint32_t (*)(const Tcb*)) : 0;
    out[i].info = info ? info(t) : 0;
  }
}

const SchedStats* sched_stats(void) { return &stats; }
