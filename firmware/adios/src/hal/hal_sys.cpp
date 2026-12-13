#include "hal.h"
#include <avr/wdt.h>
#include <avr/boot.h>
#include <avr/io.h>
#include <EEPROM.h>

// ---- reset cause: capture MCUSR before anything can disturb it ----
uint8_t g_mcusr_copy __attribute__((section(".noinit")));
void hal_early_mcusr(void) __attribute__((naked, used, section(".init3")));
void hal_early_mcusr(void) {
  g_mcusr_copy = MCUSR;
  MCUSR = 0;
  wdt_disable();   // a pending watchdog reset must not loop us forever
}

uint8_t hal_reset_flags(void) { return g_mcusr_copy; }

void hal_wdt_start(void) { wdt_enable(WDTO_4S); }

void hal_reboot(void) {
  uart.flush();
  wdt_enable(WDTO_500MS);   // long enough for older bootloaders to reach the app
  for (;;) { }
}

void hal_signature(uint8_t sig[3]) {
  // The SIGRD+LPM sequence must complete within 3 cycles: an interrupt in the
  // window makes LPM return flash contents instead of the signature row.
  uint8_t sreg = SREG;
  cli();
  sig[0] = boot_signature_byte_get(0);
  sig[1] = boot_signature_byte_get(2);
  sig[2] = boot_signature_byte_get(4);
  SREG = sreg;
}

// ---- EEPROM ----
uint16_t hal_eeprom_size(void) { return (uint16_t)EEPROM.length(); }

bool hal_eeprom_read(uint16_t addr, uint8_t* v) {
  if (addr >= EEPROM.length()) return false;
  *v = EEPROM.read(addr);
  return true;
}

bool hal_eeprom_update(uint16_t addr, uint8_t v) {
  if (addr >= EEPROM.length()) return false;
  EEPROM.update(addr, v);
  return true;
}

// ---- SRAM accounting ----
extern char  __data_start;
extern char  __bss_end;
extern char  __heap_start;
extern char* __brkval;

static uint8_t* paint_end;

void hal_mem_paint_stack(void) {
  uint8_t* p = (uint8_t*)&__heap_start;
  uint8_t* e = (uint8_t*)(uintptr_t)SP - STACK_GUARD_RESERVE;
  paint_end = p;
  if (e <= p) return;
  while (p < e) *p++ = STACK_PAINT;
  paint_end = e;
}

uint16_t hal_mem_sram_total(void)   { return (uint16_t)(RAMEND - RAMSTART + 1); }
uint16_t hal_mem_static_bytes(void) { return (uint16_t)(&__bss_end - &__data_start); }
bool     hal_mem_heap_used(void)    { return __brkval != 0; }

uint16_t hal_mem_gap_now(void) {
  uint8_t* heap_end = __brkval ? (uint8_t*)__brkval : (uint8_t*)&__heap_start;
  return (uint16_t)((uint8_t*)(uintptr_t)SP - heap_end);
}

uint16_t hal_mem_gap_untouched(void) {
  uint8_t* start = (uint8_t*)&__heap_start;
  uint8_t* p = start;
  while (p < paint_end && *p == STACK_PAINT) p++;
  return (uint16_t)(p - start);
}
