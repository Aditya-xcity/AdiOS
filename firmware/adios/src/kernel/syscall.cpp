#include "syscall.h"
#include "sched.h"
#include "pool.h"
#include "kernel.h"
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../shell/shell.h"

// The pool's error codes are the syscall error codes: no translation table needed.
static_assert(SYS_EINVAL == POOL_E_SIZE && SYS_ENOMEM == POOL_E_NOMEM && SYS_EHANDLE == POOL_E_HANDLE &&
              SYS_EPERM == POOL_E_OWNER && SYS_EDOUBLE == POOL_E_DOUBLE && SYS_ERANGE == POOL_E_RANGE &&
              SYS_ECORRUPT == POOL_E_CORRUPT, "syscall and pool error codes must agree");

int16_t syscall(uint8_t num, uint16_t a, uint16_t b, uint16_t c) {
  Tcb* t = sched_current();
  uint8_t who = t ? t->pid : OWNER_KERNEL;
  switch (num) {
    case SYS_NOP:
      return 0;
    case SYS_YIELD:
      return t ? 0 : SYS_ESTATE;
    case SYS_SLEEP:
      if (!t) return SYS_ESTATE;
      if (a == 0) return SYS_EINVAL;
      sched_sleep(t, a, hal_millis());
      return 0;
    case SYS_EXIT:
      if (!t) return SYS_ESTATE;
      sched_exit(t);
      return 0;
    case SYS_ALLOC: {
      uint8_t h;
      int8_t r = pool_alloc(who, a, &h);
      if (r == POOL_E_CORRUPT) kernel_fault(KF_POOL);
      return r ? r : h;
    }
    case SYS_FREE: {
      if (a > 63) return SYS_EHANDLE;
      int8_t r = pool_free(who, (uint8_t)a);
      if (r == POOL_E_CORRUPT) kernel_fault(KF_POOL);
      return r;
    }
    case SYS_LED:
      if (a > 1 || b > 3 || (b == LED_BLINK && (c < 50 || c > 5000))) return SYS_EINVAL;
      led_set((uint8_t)a, (LedMode)b, c);
      return 0;
    case SYS_TONE:
      if (a != 0 && (a < 20 || a > 8000)) return SYS_EINVAL;
      return buzzer_note(who, a) ? 0 : SYS_EBUSY;
    case SYS_NOTIFY:
      if (a >= NOTE_COUNT) return SYS_EINVAL;
      shell_notify(who, (uint8_t)a);
      return 0;
  }
  return SYS_ENOSYS;
}
