// Host-side unit tests for the real scheduler source (firmware/adios/src/kernel/sched.cpp).
// SOURCES: ../../firmware/adios/src/kernel/sched.cpp ../../firmware/adios/src/kernel/pool.cpp
#include <cstdio>
#include <cstring>
#include <vector>
#include "sched.h"
#include "pool.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// ---- fake task types -------------------------------------------------------------------
enum { SPIN = 0, SLEEPER, MEMTASK, PERIODIC, EXITER, SLOW, NTYPES };
static uint32_t fake_us;
static uint32_t clock_us() { return fake_us; }
static uint32_t slow_cost;                          // microseconds the SLOW task "takes"

static std::vector<uint8_t> order;                  // pids in execution order
static int run_count[16], stop_calls, pause_calls, resume_calls;
static bool fail_start;
static Tcb* seen_in_start; static Tcb* seen_in_run;
static uint32_t last_run_now[16];

static void run_common(Tcb* t, uint32_t now) {
  order.push_back(t->pid); run_count[t->pid]++; last_run_now[t->pid] = now;
  seen_in_run = sched_current();
  fake_us += 50;
}
static void spin_run(Tcb* t, uint32_t now) { run_common(t, now); }
static void sleeper_run(Tcb* t, uint32_t now) { run_common(t, now); sched_sleep(t, 100, now); }
static void periodic_run(Tcb* t, uint32_t now) { run_common(t, now); sched_sleep_periodic(t, now, 100); }
static void exiter_run(Tcb* t, uint32_t now) { run_common(t, now); sched_exit(t); }
static void slow_run(Tcb* t, uint32_t now) { run_common(t, now); fake_us += slow_cost; }
static void mem_run(Tcb* t, uint32_t now) { run_common(t, now); }
static int8_t mem_start(Tcb* t, uint16_t, uint16_t, uint32_t) {
  seen_in_start = sched_current();
  uint8_t h;
  if (pool_alloc(t->pid, 10, &h) != POOL_OK) return SCHED_E_NOMEM;
  t->u[0] = h;
  return fail_start ? SCHED_E_NOMEM : SCHED_OK;     // fail AFTER allocating: cleanup must still happen
}
static void any_stop(Tcb*) { stop_calls++; }
static void any_pause(Tcb*) { pause_calls++; }
static void any_resume(Tcb*, uint32_t) { resume_calls++; }
static uint32_t any_info(const Tcb* t) { return 1000u + t->pid; }

static const TaskOps OPS[NTYPES] = {
  { spin_run,     nullptr,   any_stop, any_pause, any_resume, any_info, "SPIN" },
  { sleeper_run,  nullptr,   nullptr,  nullptr,   nullptr,    nullptr,  "SLEEP" },
  { mem_run,      mem_start, any_stop, nullptr,   nullptr,    nullptr,  "MEM" },
  { periodic_run, nullptr,   nullptr,  nullptr,   nullptr,    nullptr,  "PERIODIC" },
  { exiter_run,   nullptr,   any_stop, nullptr,   nullptr,    nullptr,  "EXIT" },
  { slow_run,     nullptr,   nullptr,  nullptr,   nullptr,    nullptr,  "SLOW" },
};

static void reset() {
  pool_init();
  sched_init(OPS, NTYPES);
  order.clear(); std::memset(run_count, 0, sizeof(run_count)); std::memset(last_run_now, 0, sizeof(last_run_now));
  stop_calls = pause_calls = resume_calls = 0; fail_start = false; fake_us = 0; slow_cost = 0;
  seen_in_start = seen_in_run = nullptr;
}
static uint8_t mk(uint8_t type, uint32_t now = 0) { uint8_t pid = 0; int8_t r = sched_create(type, 0, 0, now, &pid); return r == SCHED_OK ? pid : 0; }
static int poll(uint32_t now, int n = 1) { int ran = 0; for (int i = 0; i < n; i++) ran += sched_poll(now, clock_us); return ran; }
static uint8_t state_of(uint8_t pid) { SchedEntry e[SCHED_SLOTS]; sched_snapshot(e); for (auto& x : e) if (x.pid == pid) return x.state; return 255; }

static void creation_and_slots() {
  reset();
  uint8_t p[4];
  for (int i = 0; i < 4; i++) { p[i] = mk(SPIN); CHECK(p[i] != 0); CHECK(p[i] >= 1 && p[i] <= SCHED_MAX_PID); }
  for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) CHECK(p[i] != p[j]);     // unique pids
  uint8_t x = 0;
  CHECK(sched_create(SPIN, 0, 0, 0, &x) == SCHED_E_SLOT);                               // table full
  CHECK(sched_create(99, 0, 0, 0, &x) == SCHED_E_TYPE);
  CHECK(sched_live() == 4);
  CHECK(sched_kill(p[2]) == SCHED_OK);
  CHECK(sched_live() == 3);
  uint8_t q = mk(SPIN);                                                                 // reuses the finished slot
  CHECK(q != 0);
  for (int i = 0; i < 4; i++) if (i != 2) CHECK(q != p[i]);                              // new pid never collides with a live one
  CHECK(sched_live() == 4);
  CHECK(sched_find_type(SLEEPER) == nullptr && sched_find_type(SPIN) != nullptr);

  // pid wrap-around: a long-lived task keeps its pid while many short-lived ones come and go
  reset();
  uint8_t keeper = mk(SPIN);
  uint8_t prev = 0;
  bool distinct = true, in_range = true;
  for (int i = 0; i < 60; i++) {
    if (prev) sched_kill(prev);
    prev = mk(SPIN);
    distinct &= (prev != 0 && prev != keeper);
    in_range &= (prev >= 1 && prev <= SCHED_MAX_PID);
  }
  CHECK(distinct && in_range);
}

static void fairness() {
  reset();
  uint8_t a = mk(SPIN), b = mk(SPIN), c = mk(SPIN);
  CHECK(poll(10, 300) == 300);
  CHECK(run_count[a] == 100 && run_count[b] == 100 && run_count[c] == 100);
  bool cyc = true;
  for (size_t i = 3; i < order.size(); i++) cyc &= (order[i] == order[i - 3]);           // strict round robin
  CHECK(cyc);
  bool each = true;
  for (size_t i = 0; i + 2 < order.size(); i += 3) each &= (order[i] != order[i + 1] && order[i + 1] != order[i + 2] && order[i] != order[i + 2]);
  CHECK(each);
  reset();
  CHECK(poll(0) == 0);                                                                    // nothing to run
}

static void sleep_wake_and_rollover() {
  reset();
  uint8_t s = mk(SLEEPER, 1000);
  CHECK(poll(1000) == 1 && run_count[s] == 1);                // first run when created
  CHECK(state_of(s) == TS_WAITING);
  CHECK(poll(1099) == 0);                                     // 1 ms early
  CHECK(poll(1100) == 1 && run_count[s] == 2);                // exactly at the deadline
  CHECK(poll(1199) == 0);
  CHECK(poll(1200) == 1);

  // millis() rollover: the deadline wraps past 2^32
  reset();
  uint32_t t0 = 0xFFFFFFF0u;
  s = mk(SLEEPER, t0);
  CHECK(poll(t0) == 1);                                       // deadline = t0 + 100 = 0x54 (wrapped)
  CHECK(poll(0xFFFFFFFFu) == 0);                              // still before the wrap
  CHECK(poll(0x00000053u) == 0);                              // after the wrap, 1 ms early
  CHECK(poll(0x00000054u) == 1 && run_count[s] == 2);
  CHECK(poll(0x00000054u + 99) == 0 && poll(0x00000054u + 100) == 1);

  // periodic: keeps its phase, never bursts to catch up
  reset();
  uint8_t p = mk(PERIODIC, 0);
  CHECK(poll(0) == 1);                                        // wake = 100
  CHECK(poll(100) == 1);                                      // wake = 200
  CHECK(poll(200) == 1);                                      // wake = 300
  CHECK(poll(950) == 1);                                      // very late: next deadline = 950 + 100, NOT 400
  CHECK(poll(951) == 0 && poll(1049) == 0);
  CHECK(poll(1050) == 1 && run_count[p] == 5);
  reset();
  p = mk(PERIODIC, 0xFFFFFF00u);                              // periodic across the rollover
  uint32_t now = 0xFFFFFF00u; int runs = 0;
  for (int i = 0; i < 100; i++) { runs += poll(now); now += 10; }
  CHECK(runs == 10);                                          // 1000 ms elapsed at one run per 100 ms
}

static void pause_resume_kill() {
  reset();
  uint8_t s = mk(SLEEPER, 0);
  CHECK(poll(0) == 1);                                        // sleeping until 100
  CHECK(sched_pause(s) == SCHED_OK && state_of(s) == TS_PAUSED);
  CHECK(sched_pause(s) == SCHED_E_STATE);                     // already paused
  CHECK(poll(500, 5) == 0);                                   // a paused task never runs, even past its deadline
  CHECK(sched_resume(s, 500) == SCHED_OK);
  CHECK(poll(500) == 1);                                      // it was waiting; the deadline passed while paused
  CHECK(sched_resume(s, 500) == SCHED_E_STATE);               // not paused any more

  reset();                                                    // resume BEFORE the deadline: must keep waiting
  s = mk(SLEEPER, 0);
  poll(0);                                                    // deadline 100
  sched_pause(s);
  sched_resume(s, 40);
  CHECK(state_of(s) == TS_WAITING);
  CHECK(poll(60) == 0);
  CHECK(poll(99) == 0);
  CHECK(poll(100) == 1);

  reset();                                                    // pausing a READY task resumes as READY
  uint8_t a = mk(SPIN), b = mk(SPIN);
  CHECK(sched_pause(a) == SCHED_OK);
  poll(0, 10);
  CHECK(run_count[a] == 0 && run_count[b] == 10);
  CHECK(pause_calls == 1);
  CHECK(sched_resume(a, 0) == SCHED_OK && state_of(a) == TS_READY && resume_calls == 1);
  poll(0, 10);
  CHECK(run_count[a] == 5);

  CHECK(sched_pause(99) == SCHED_E_NOTASK && sched_resume(99, 0) == SCHED_E_NOTASK && sched_kill(99) == SCHED_E_NOTASK);
  CHECK(sched_kill(0) == SCHED_E_NOTASK);
  CHECK(sched_kill(a) == SCHED_OK && state_of(a) == TS_TERMINATED && stop_calls == 1);
  CHECK(sched_kill(a) == SCHED_E_STATE);                      // already ended
  CHECK(sched_pause(a) == SCHED_E_STATE && sched_resume(a, 0) == SCHED_E_STATE);
  int before = run_count[a];
  poll(0, 10);
  CHECK(run_count[a] == before);
}

static void resource_cleanup() {
  reset();
  PoolStats ps;
  uint8_t m = mk(MEMTASK);
  CHECK(m != 0 && pool_owner_of(m ? ((Tcb*)sched_find_type(MEMTASK))->u[0] : 0) == m);
  pool_stats(&ps); CHECK(ps.used == 1);
  CHECK(seen_in_start != nullptr && seen_in_start->pid == m);  // start() is charged to the new task
  poll(0);
  CHECK(seen_in_run != nullptr && seen_in_run->pid == m);
  CHECK(sched_current() == nullptr);                          // outside callbacks there is no current task
  CHECK(sched_kill(m) == SCHED_OK);
  pool_stats(&ps); CHECK(ps.used == 0 && stop_calls == 1);    // killing releases the task's memory

  reset();                                                    // a failing start must not leak memory or a slot
  fail_start = true;
  uint8_t x = 0;
  CHECK(sched_create(MEMTASK, 0, 0, 0, &x) == SCHED_E_NOMEM);
  pool_stats(&ps); CHECK(ps.used == 0);
  CHECK(sched_live() == 0);
  fail_start = false;
  uint8_t after_fail = mk(SPIN);
  CHECK(after_fail == 1);                                     // a failed start does not consume a pid
  sched_kill(after_fail);
  for (int i = 0; i < 4; i++) CHECK(mk(SPIN) != 0);           // all four slots still available

  reset();                                                    // memory exhausted: start fails cleanly
  uint8_t hh;
  for (int i = 0; i < 8; i++) pool_alloc(0, 32, &hh);
  CHECK(sched_create(MEMTASK, 0, 0, 0, &x) == SCHED_E_NOMEM);
  CHECK(sched_live() == 0);

  reset();                                                    // self-exit also cleans up and stops the task
  uint8_t e = mk(EXITER);
  poll(0, 5);
  CHECK(run_count[e] == 1 && state_of(e) == TS_TERMINATED && stop_calls == 1);

  reset();                                                    // shutdown ends everything
  mk(MEMTASK); mk(SPIN); mk(SLEEPER);
  sched_shutdown();
  CHECK(sched_live() == 0);
  pool_stats(&ps); CHECK(ps.used == 0);
  CHECK(poll(0, 10) == 0);
}

static void overrun_and_stats() {
  reset();
  uint8_t slow = mk(SLOW), good = mk(SPIN);
  slow_cost = SCHED_OVERRUN_US - 50;                          // run_common adds 50: total exactly the limit
  poll(0, 2);
  CHECK(state_of(slow) != TS_TERMINATED);                     // at the limit: allowed
  slow_cost = SCHED_OVERRUN_US - 49;                          // one microsecond over
  poll(0, 2);
  CHECK(state_of(slow) == TS_TERMINATED);
  CHECK(sched_stats()->overruns == 1);
  int g = run_count[good];
  poll(0, 10);
  CHECK(run_count[good] > g);                                 // the system keeps running
  CHECK(sched_stats()->max_run_us >= SCHED_OVERRUN_US);

  // a task that declared sched_allow_slow() may take far longer than 20 ms (a link wait) but not longer than its own limit
  reset();
  uint8_t sl = mk(SLOW);
  sched_allow_slow(&*[&]() { SchedEntry en[SCHED_SLOTS]; sched_snapshot(en); (void)en; return sched_find_type(SLOW); }());
  slow_cost = 60000;                                          // 60 ms: would be killed without the allowance
  poll(0, 2);
  CHECK(state_of(sl) != TS_TERMINATED && sched_stats()->overruns == 0);
  slow_cost = SCHED_OVERRUN_SLOW_US;                          // beyond even the long limit
  poll(0, 2);
  CHECK(state_of(sl) == TS_TERMINATED && sched_stats()->overruns == 1);

  reset();
  uint8_t a = mk(SPIN);
  poll(0, 3);
  SchedEntry e[SCHED_SLOTS]; sched_snapshot(e);
  bool found = false;
  for (auto& x : e) if (x.pid == a) { found = true; CHECK(x.info == 1000u + a && x.state == TS_READY && x.type == SPIN); }
  CHECK(found);
  CHECK(sched_type_name(SPIN) && std::strcmp(sched_type_name(SPIN), "SPIN") == 0 && sched_type_name(77) == nullptr);
  CHECK(sched_stats()->created == 1);
}

int main() {
  creation_and_slots();
  fairness();
  sleep_wake_and_rollover();
  pause_resume_kill();
  resource_cleanup();
  overrun_and_stats();
  std::printf("%d/%d scheduler checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
