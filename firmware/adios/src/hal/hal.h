// AdiOS Hardware Abstraction Layer. Everything above this layer touches
// hardware only through these functions.
#pragma once
#include <Arduino.h>
#include "../config/config.h"
#include "../utils/timeutil.h"

enum { HAL_LED_RED = 0, HAL_LED_GREEN = 1, HAL_LED_COUNT = 2 };

// ---- console (UART0; RX/TX are interrupt-driven inside the Arduino core) ----
class Uart : public Stream {                       // UART0 driver (hal_uart.cpp); replaces the core's HardwareSerial
 public:
  void begin(uint32_t baud);
  void end(void);
  int  available(void) override;
  int  peek(void) override;
  int  read(void) override;
  int  availableForWrite(void);
  uint8_t errors(uint8_t which);                  // receive errors since boot: 0 ring overflow, 1 hardware overrun, 2 framing
  void flush(void) override;
  size_t write(uint8_t b) override;
  using Print::write;
};
extern Uart uart;
void hal_uart_set_idle(void (*fn)(void));        // hook run while a write waits for tx-ring space
void hal_serial_init(void);
Stream& hal_console(void);                         // UART0 + optional output mirror
void    hal_console_set_sink(void (*sink)(uint8_t));
void    hal_console_capture(bool on);              // mirror bytes to the sink while true

// ---- time (millis() is Timer0 overflow ISR driven; Timer0 is owned by the core) ----
uint32_t hal_millis(void);
uint32_t hal_micros(void);
static inline bool hal_elapsed(uint32_t start, uint32_t dur) {
  return time_elapsed(hal_millis(), start, dur);
}
void     hal_time_poll(void);   // must be called more often than every 49 days
uint32_t hal_uptime_s(void);

// ---- GPIO: only the three verified outputs are ever configured ----
void hal_gpio_init(void);
void hal_led_write(uint8_t led, bool on);
void hal_buzzer_tone(uint16_t hz);   // Timer2 via tone()
void hal_buzzer_dc(bool on);         // plain DC level (active buzzer)
void hal_buzzer_silence(void);

// ---- I2C / LCD ----
void    hal_i2c_init(void);
uint8_t hal_i2c_scan(uint8_t* out, uint8_t max);   // 7-bit addrs 0x08..0x77
bool    hal_lcd_init(void);                         // false -> degraded (no LCD)
bool    hal_lcd_present(void);
uint8_t hal_lcd_addr(void);
void    hal_lcd_write(uint8_t col, uint8_t row, const char* s, uint8_t n);
void    hal_lcd_cursor(bool on, uint8_t col, uint8_t row);   // underline cursor
void    hal_lcd_glyph_row(uint8_t slot, uint8_t row, uint8_t bits);   // one pixel row of a custom character
void    hal_lcd_glyph(uint8_t slot, const uint8_t* rows);    // custom character 0..7 (CGRAM), 8 rows of 5 pixels
#if ADIOS_DEBUG
uint16_t hal_lcd_i2c_soak(uint16_t n);   // n raw transactions to the LCD; returns how many were NACKed/failed
#endif

// ---- system ----
uint8_t hal_reset_flags(void);                      // MCUSR as seen at startup (may be 0)
void    hal_reboot(void) __attribute__((noreturn)); // watchdog reset
void    hal_wdt_start(void);                        // hardware watchdog, 4 s timeout (hal_sys.cpp): a hung main loop or task reboots the board
static inline void hal_wdt_kick(void) { __asm__ __volatile__("wdr"); }
void    hal_signature(uint8_t sig[3]);              // device signature bytes

// ---- EEPROM (bounds-checked, wear-conscious) ----
uint16_t hal_eeprom_size(void);
bool     hal_eeprom_read(uint16_t addr, uint8_t* v);
bool     hal_eeprom_update(uint16_t addr, uint8_t v);   // writes only if changed

// ---- SRAM accounting ----
void     hal_mem_paint_stack(void);   // call once, early, from shallow stack depth
uint16_t hal_mem_sram_total(void);
uint16_t hal_mem_static_bytes(void);  // .data + .bss
bool     hal_mem_heap_used(void);     // true if malloc() was ever used
uint16_t hal_mem_gap_now(void);       // SP - heap end
uint16_t hal_mem_gap_untouched(void); // bytes above heap start the stack never reached
