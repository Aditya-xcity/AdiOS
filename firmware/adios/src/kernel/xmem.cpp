#include "xmem.h"
#if ADIOS_VM
#include <Arduino.h>
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../drivers/display.h"
#include "../shell/shell.h"
#include "sched.h"
#include "vm.h"
#include "xalloc.h"

static LinkClient lc;
static bool     linked, vm_ready, in_yield;
static uint32_t baud_now = SERIAL_BAUD;
static uint32_t last_tx, ping_at;
static uint8_t  ping_fail;

static void io_tx(void*, const uint8_t* d, uint8_t n) { uart.write(d, n); last_tx = hal_millis(); }
static int16_t io_rx(void*) { return uart.available() ? uart.read() : -1; }
static uint32_t io_now(void*) { return hal_millis(); }
static void io_wait(void*) { xmem_yield(); }

static const LinkIo io = { io_tx, io_rx, io_now, io_wait, 0 };

static void set_baud(uint32_t b) {
  uart.flush();                         // the last frame must leave the shifter at the OLD rate
  uart.end();
  uart.begin(b);
  baud_now = b;
  for (uint32_t t0 = hal_millis(); !time_elapsed(hal_millis(), t0, LINK_SWITCH_MS);) xmem_yield();   // the host must have switched too
}

void xmem_yield(void) {
  hal_wdt_kick();
  hal_time_poll();
  indicators_poll();
  if (in_yield || sched_current()) return;   // never re-enter from a task or from ourselves
  if (hal_mem_gap_now() < LINK_YIELD_MIN_GAP) return;   // deep in a call chain: do no extra work on top of it
  in_yield = true;
  sched_poll(hal_millis(), hal_micros);
  display_poll();
  in_yield = false;
}

static void link_down(bool polite);

static void ensure_client(void) {
  static bool inited;
  if (!inited) { link_client_init(&lc, &io, LINK_TIMEOUT_MS, LINK_ATTEMPTS); inited = true; }
}

bool     xmem_linked(void) { return linked; }
bool     xmem_ready(void) { return vm_ready; }
uint32_t xmem_baud(void) { return baud_now; }
uint32_t xmem_capacity(void) { return lc.capacity; }
const LinkClient* xmem_client(void) { return &lc; }

int8_t xmem_link_up(void) {
  ensure_client();
  if (linked) return XM_OK;
  lc.hello_done = false;
  lc.timeout_ms = LINK_NEGOTIATE_MS; lc.attempts = 1;              // a plain terminal must not make us wait long
  bool ok = link_request_baud(&lc, LINK_FAST_BAUD);
  lc.timeout_ms = LINK_TIMEOUT_MS; lc.attempts = LINK_ATTEMPTS;
  if (!ok) return XM_E_NEGOTIATE;                                  // stays at 9600, raw mode
  set_baud(LINK_FAST_BAUD);
  if (link_hello(&lc) != BE_OK) { set_baud(SERIAL_BAUD); return XM_E_HELLO; }   // host did not follow: 9600 fallback
  linked = true; ping_fail = 0; ping_at = hal_millis();
  if (!vm_ready) {
    static const VmBackend be = { link_read, link_write, &lc };
    if (vm_init(&be, lc.capacity, VM_LRU, LINK_CACHE_FRAMES) != VM_OK) { link_down(true); return XM_E_NOMEM; }
    xa_init(lc.capacity);
    vm_ready = true;
  } else {
    vm_set_online(true);
  }
  return XM_OK;
}

// polite: the host is still answering, so tell it (a BAUD request for 9600) and both ends switch together.
static void link_down(bool polite) {
  if (!linked) return;
  if (polite) {
    uint16_t t = lc.timeout_ms; uint8_t a = lc.attempts;
    lc.timeout_ms = LINK_PING_TIMEOUT_MS; lc.attempts = 1;
    link_request_baud(&lc, SERIAL_BAUD);                    // answered or not, we go back to 9600
    lc.timeout_ms = t; lc.attempts = a;
  }
  linked = false;
  if (vm_ready) vm_set_online(false);       // hits still work; misses fail fast; dirty frames stay pinned
  set_baud(SERIAL_BAUD);
}
void xmem_link_down(void) { link_down(true); }


static bool sync_req;
void xmem_request_sync(void) { sync_req = true; }

void xmem_poll(void) {
  if (!linked) return;
  if (sync_req) { sync_req = false; vm_sync(); vm_drop_clean(); return; }   // from the shallow main loop: a write-back is a deep call chain
  uint32_t now = hal_millis();
  if (!time_elapsed(now, last_tx, LINK_PING_MS) || !time_elapsed(now, ping_at, LINK_PING_MS)) return;
  ping_at = now;
  uint16_t t = lc.timeout_ms; uint8_t a = lc.attempts;
  lc.timeout_ms = LINK_PING_TIMEOUT_MS; lc.attempts = 1;
  bool ok = link_ping(&lc);
  lc.timeout_ms = t; lc.attempts = a;
  if (ok) {
    ping_fail = 0;
    if (vm_ready) { VmStats s; vm_stats(&s); if (s.offline) vm_set_online(true); }
    return;
  }
  if (++ping_fail >= LINK_PING_FAILS) { link_down(false); shell_notify(0, NOTE_LINK_LOST); }
}

int16_t xmem_getc(void) {
  if (!linked) return uart.available() ? uart.read() : -1;
  int16_t k = link_key_pop(&lc);
  if (k >= 0) return k;
  link_pump(&lc, 16);
  return link_key_pop(&lc);
}
#endif
