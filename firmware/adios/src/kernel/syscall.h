// Software-dispatched kernel services. This is a calling convention and a set of validity and
// ownership rules, NOT hardware privilege separation: all code runs in the same address space and
// anything could in principle bypass it. Tasks are written to use it so that resource ownership is
// enforced in one place.
//
// The caller is whoever is running: the current task, or the shell/kernel (pid 0) when no task is.
// Return value: >= 0 success (some calls return a value), < 0 error.
#pragma once
#include <stdint.h>

enum {
  SYS_NOP = 0,      // does nothing, returns 0
  SYS_YIELD,        // give up the CPU (a task callback returning does the same)
  SYS_SLEEP,        // a = milliseconds (1..65535): sleep without blocking anything
  SYS_EXIT,         // end the calling task
  SYS_ALLOC,        // a = size; returns a handle (0..63)
  SYS_FREE,         // a = handle
  SYS_LED,          // a = led (0 red, 1 green), b = mode (0 off, 1 on, 2 blink, 3 heartbeat), c = period ms
  SYS_TONE,         // a = Hz (20..8000), 0 = silence; claims the buzzer for the caller
  SYS_NOTIFY,       // a = notification code (see shell.h); printed on the serial console only
  SYS_COUNT
};

enum {
  SYS_EINVAL   = -1,   // bad argument
  SYS_ENOMEM   = -2,
  SYS_EHANDLE  = -3,
  SYS_EPERM    = -4,   // not the owner / not allowed
  SYS_EDOUBLE  = -5,
  SYS_ERANGE   = -6,
  SYS_ECORRUPT = -7,
  SYS_ENOSYS   = -8,   // unknown call number
  SYS_EBUSY    = -9,   // buzzer held by someone else, or sound is off
  SYS_ESTATE   = -10   // call not valid in this context (e.g. SYS_SLEEP from the shell)
};

int16_t syscall(uint8_t num, uint16_t a, uint16_t b, uint16_t c);

static inline int16_t sys_sleep(uint16_t ms)                     { return syscall(SYS_SLEEP, ms, 0, 0); }
static inline int16_t sys_exit(void)                             { return syscall(SYS_EXIT, 0, 0, 0); }
static inline int16_t sys_alloc(uint16_t size)                   { return syscall(SYS_ALLOC, size, 0, 0); }
static inline int16_t sys_free(uint8_t handle)                   { return syscall(SYS_FREE, handle, 0, 0); }
static inline int16_t sys_led(uint8_t led, uint8_t mode, uint16_t period) { return syscall(SYS_LED, led, mode, period); }
static inline int16_t sys_tone(uint16_t hz)                      { return syscall(SYS_TONE, hz, 0, 0); }
static inline int16_t sys_notify(uint8_t code)                   { return syscall(SYS_NOTIFY, code, 0, 0); }
