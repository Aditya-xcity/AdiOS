// Cooperative round-robin scheduler. Pure C++ (no Arduino dependency), host unit-tested.
//
// What this is: a table of 4 task control blocks and a loop that runs ONE ready task callback per
// call to sched_poll(). A callback does a bounded amount of work and returns (it may put itself to
// sleep or end). There is no preemption, no per-task stack and no memory protection: a callback
// that never returns would hang the system. The only defence is detection: a callback that takes
// longer than SCHED_OVERRUN_US is terminated afterwards and counted.
//
// Task-owned memory lives in the allocator pool under the task's pid and is released whenever the
// task ends (killed, exited or terminated for overrunning).
#pragma once
#include <stdint.h>

#define SCHED_SLOTS       4
#define SCHED_OVERRUN_US  20000UL      // a callback longer than this is terminated after the fact
#define SCHED_OVERRUN_SLOW_US 3500000UL  // limit for a task that declared sched_allow_slow(): its callback waits for the laptop link (3 attempts x 1 s)
#define SCHED_MAX_PID     14           // pids fit the allocator's 4-bit owner field (15 = VM frames)

enum TaskState : uint8_t { TS_NONE = 0, TS_READY, TS_RUNNING, TS_WAITING, TS_PAUSED, TS_TERMINATED };

enum {
  SCHED_OK = 0, SCHED_E_SLOT = -1, SCHED_E_TYPE = -2, SCHED_E_NOTASK = -3, SCHED_E_STATE = -4,
  SCHED_E_NOMEM = -6, SCHED_E_BUSY = -7, SCHED_E_ARG = -8, SCHED_E_OFF = -9   // start() failures
};

struct Tcb {
  uint8_t  pid;        // 0 = empty slot
  uint8_t  state;
  uint8_t  type;
  uint8_t  flags;
  uint32_t wake;       // absolute millis() deadline while WAITING
  uint16_t runs;       // callbacks executed (wraps)
  uint16_t max_us;     // longest callback (saturating); 0 if no clock was supplied
  uint8_t  u[4];       // private state of the task type
};

// Per task type (stored in PROGMEM on AVR; any function pointer except `run` may be null).
struct TaskOps {
  void    (*run)(Tcb* t, uint32_t now);                                   // one bounded step
  int8_t  (*start)(Tcb* t, uint16_t a, uint16_t b, uint32_t now);         // 0 or a SCHED_E_* code
  void    (*stop)(Tcb* t);                                                // release non-pool resources
  void    (*pause)(Tcb* t);
  void    (*resume)(Tcb* t, uint32_t now);
  uint32_t (*info)(const Tcb* t);                                         // value shown by ps
  const char* name;                                                       // PROGMEM, upper case
};

void   sched_init(const TaskOps* ops, uint8_t n_types);
int8_t sched_create(uint8_t type, uint16_t a, uint16_t b, uint32_t now, uint8_t* pid);
// Runs at most one ready task. Returns true if a callback ran. `clock_us` may be null.
bool   sched_poll(uint32_t now, uint32_t (*clock_us)(void));

int8_t sched_kill(uint8_t pid);
int8_t sched_pause(uint8_t pid);
int8_t sched_resume(uint8_t pid, uint32_t now);
void   sched_shutdown(void);                    // terminate everything (reboot, kernel fault)

// For use inside callbacks / start / stop:
Tcb*   sched_current(void);                     // the task whose code is running, or null (shell)
void   sched_sleep(Tcb* t, uint16_t ms, uint32_t now);
void   sched_sleep_periodic(Tcb* t, uint32_t now, uint16_t period_ms);   // drift-free, no catch-up bursts
void   sched_exit(Tcb* t);
// A task whose callback does bounded work but may WAIT on the external-memory link (the virtual CPU) declares it: a page miss that
// meets a slow PC (measured stalls of 20-65 ms) must not be mistaken for a runaway callback. Everything else keeps the 20 ms limit.
void   sched_allow_slow(Tcb* t);

// Inspection.
uint8_t sched_live(void);                       // tasks that are not terminated
Tcb*    sched_find_type(uint8_t type);          // first live task of a type, or null
const char* sched_type_name(uint8_t type);      // PROGMEM string, or null
struct SchedEntry { uint8_t pid, state, type; uint32_t info; };
void    sched_snapshot(SchedEntry out[SCHED_SLOTS]);
struct SchedStats { uint16_t max_run_us, max_gap_ms; uint8_t overruns, created; };   // max_gap_ms: longest time between two sched_poll calls (responsiveness)
const SchedStats* sched_stats(void);
