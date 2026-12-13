#include "kernel.h"
#include "../hal/hal.h"
#include "../drivers/indicators.h"
#include "../drivers/display.h"
#include "../shell/shell.h"
#include "pool.h"
#include "sched.h"
#include "tasks.h"
static void print_yield(void);
#if ADIOS_VM
#include "xmem.h"
#endif

static uint8_t fault_code;

void kernel_fault(uint8_t code) {
  if (fault_code) return;
  fault_code = code;
  sched_shutdown();                         // stop every task: their resources are released
  led_set(HAL_LED_RED, LED_ON, 0);          // critical error: red steady
}
uint8_t kernel_fault_code(void) { return fault_code; }

#define CON (hal_console())

static void post_hex(uint8_t v) {
  if (v < 16) CON.print('0');
  CON.print(v, HEX);
}

void kernel_boot(void) {
  // Paint first, from the shallowest possible stack, so the high-water mark is meaningful.
  hal_mem_paint_stack();
  pool_init();
  tasks_init();

  hal_serial_init();
  hal_gpio_init();
  indicators_init();
  hal_time_poll();

  CON.println();
  CON.println(F("AdiOS BIOS " ADIOS_VERSION_SHORT));
  uint8_t sig[3];
  hal_signature(sig);
  CON.print(F("MCU signature "));
  post_hex(sig[0]); post_hex(sig[1]); post_hex(sig[2]);
  if (sig[0] == 0x1E && sig[1] == 0x95 && sig[2] == 0x0F) CON.println(F(" = ATmega328P"));
  else CON.println(F(" (invalid read, chip unverified)"));

  CON.println(F("Initializing hardware..."));
  CON.println(F("  GPIO     OK"));

  hal_i2c_init();
  uint8_t found[8];
  uint8_t nfound = hal_i2c_scan(found, sizeof(found));
  CON.print(F("  I2C scan "));
  if (!nfound) CON.print(F("no devices"));
  for (uint8_t i = 0; i < nfound; i++) { CON.print(F("0x")); CON.print(found[i], HEX); CON.print(' '); }
  CON.println();

  bool lcd_ok = hal_lcd_init();
  if (lcd_ok) {
    CON.print(F("  LCD      OK @0x")); CON.println(hal_lcd_addr(), HEX);
    display_init();
  } else {
    CON.println(F("  LCD      FAIL (serial only)"));
    led_pulse(HAL_LED_RED, 1000);
  }

  CON.println(F("Checking memory..."));
  CON.print(F("  SRAM ")); CON.print(hal_mem_sram_total());
  CON.print(F(" B, static ")); CON.print(hal_mem_static_bytes());
  CON.print(F(" B, stack gap ")); CON.print(hal_mem_gap_now());
  CON.println(F(" B"));
  if (hal_mem_gap_now() < STACK_GAP_WARN) {
    CON.println(F("  WARNING: stack gap below safe minimum"));
    led_pulse(HAL_LED_RED, 1000);
  }

  CON.println(F("Starting kernel..."));

  led_set(HAL_LED_GREEN, LED_ON, 0);          // steady = system ready
#if BOOT_SOUND_DEFAULT
  buzzer_play(BZ_BOOT);
#endif

  hal_console_set_sink(display_out_char);     // command output is mirrored to the LCD
  CON.println(F("System ready. Type 'help'."));
  CON.println();
  hal_wdt_start();                            // the watchdog guards everything from here on
  hal_uart_set_idle(print_yield);             // from here on, a console write that must wait lets the scheduler run
  shell_init();
}

// Runs while the console waits for UART space (a command printing at 9600 baud takes ~1 ms per byte): without this the whole
// scheduler stalls for the length of the listing (measured: a 100 ms task advanced 2 ticks during a 1.2 s `help`).
// Tasks stay silent while a command runs (shell_task_can_print), so this cannot interleave their output with the command's.
static void print_yield(void) {
  static bool busy;
  hal_wdt_kick();
  hal_time_poll();
  indicators_poll();
  if (busy || sched_current()) return;                  // never from a task, never recursively
  if (hal_mem_gap_now() < LINK_YIELD_MIN_GAP) return;   // deep in a call chain: add nothing on top of it
  busy = true;
  sched_poll(hal_millis(), hal_micros);
  busy = false;
}

void kernel_poll(void) {
  hal_wdt_kick();
  hal_time_poll();
  indicators_poll();
  sched_poll(hal_millis(), hal_micros);
  display_poll();
#if ADIOS_VM
  xmem_poll();
#endif
  shell_poll();
}
