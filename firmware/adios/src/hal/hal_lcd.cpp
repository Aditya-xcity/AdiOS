// HD44780 16x2 LCD behind a PCF8574 I2C backpack, driven directly through the AVR TWI
// peripheral (polled, bounded waits). Replaces Wire + LiquidCrystal_I2C: less flash, less SRAM,
// and faster at the RATED 100 kHz because a whole run of characters is sent in a single I2C
// transaction (the library used four transactions plus delays per character).
//
// Backpack pin map (the common one, same as LiquidCrystal_I2C): P0=RS P1=RW P2=EN P3=BL P4..P7=D4..D7.
//
// Timing rules honoured (HD44780): each nibble is latched by an EN pulse that is one I2C byte
// long (>= 90 us at 100 kHz, datasheet minimum 0.23 us); consecutive characters are >= 90 us
// apart, above the 37 us execution time. At 400 kHz that gap would be 22 us, so the driver is
// limited to 100 kHz (see config.h).
#include "hal.h"
#include <avr/io.h>

#define LCD_BL 0x08
#define LCD_EN 0x04
#define LCD_RS 0x01

static bool    present;
static uint8_t addr_used;
static uint8_t dispctl = 0x0C;          // display on, cursor off, blink off
static bool    cursor_on;

// ------------------------------------------------------------------ polled TWI master
static bool twi_wait(void) {
  uint16_t n = 0;
  while (!(TWCR & _BV(TWINT))) {
    if (++n == 0) { TWCR = 0; TWCR = _BV(TWEN); return false; }   // bus stuck: reset the TWI unit
  }
  return true;
}

static void twi_stop(void) {
  TWCR = _BV(TWINT) | _BV(TWEN) | _BV(TWSTO);
  uint16_t n = 0;
  while ((TWCR & _BV(TWSTO)) && ++n) { }
}

// START + SLA+W. Returns true only if the device ACKs its address.
static bool twi_begin(uint8_t addr7) {
  TWCR = _BV(TWINT) | _BV(TWSTA) | _BV(TWEN);
  if (!twi_wait()) return false;
  uint8_t st = TWSR & 0xF8;
  if (st != 0x08 && st != 0x10) { twi_stop(); return false; }
  TWDR = (uint8_t)(addr7 << 1);
  TWCR = _BV(TWINT) | _BV(TWEN);
  if (!twi_wait()) return false;
  if ((TWSR & 0xF8) != 0x18) { twi_stop(); return false; }
  return true;
}

static bool twi_put(uint8_t b) {
  TWDR = b;
  TWCR = _BV(TWINT) | _BV(TWEN);
  if (!twi_wait()) return false;
  return (TWSR & 0xF8) == 0x28;
}

void hal_i2c_init(void) {
  digitalWrite(SDA, HIGH);               // internal pull-ups, as Wire did (the backpack also has its own)
  digitalWrite(SCL, HIGH);
  TWSR = 0;                              // prescaler 1
  TWBR = (uint8_t)(((F_CPU / LCD_I2C_HZ) - 16) / 2);
  TWCR = _BV(TWEN);
}

uint8_t hal_i2c_scan(uint8_t* out, uint8_t max) {
  uint8_t n = 0;
  for (uint8_t a = 0x08; a <= 0x77; a++) {
    if (twi_begin(a)) {
      twi_stop();
      if (n < max) out[n] = a;
      n++;
    }
  }
  return n > max ? max : n;
}

// ------------------------------------------------------------------ HD44780 over the expander
// One LCD byte = four expander bytes: high nibble with EN, high nibble, low nibble with EN, low nibble.
static bool put_byte(uint8_t v, uint8_t rs) {
  uint8_t hi = (uint8_t)((v & 0xF0) | rs | LCD_BL);
  uint8_t lo = (uint8_t)(((v << 4) & 0xF0) | rs | LCD_BL);
  return twi_put(hi | LCD_EN) && twi_put(hi) && twi_put(lo | LCD_EN) && twi_put(lo);
}

static bool lcd_cmd(uint8_t c) {
  if (!twi_begin(addr_used)) return false;
  bool ok = put_byte(c, 0);
  twi_stop();
  return ok;
}

static bool lcd_nibble(uint8_t n) {      // used only by the reset sequence (8-bit mode commands)
  if (!twi_begin(addr_used)) return false;
  bool ok = twi_put((uint8_t)(n | LCD_BL | LCD_EN)) && twi_put((uint8_t)(n | LCD_BL));
  twi_stop();
  return ok;
}

static uint8_t ddram(uint8_t col, uint8_t row) {
  return (uint8_t)(0x80 | ((row ? 0x40 : 0x00) + col));
}

bool hal_lcd_init(void) {
  uint8_t a = 0;
  if (twi_begin(LCD_ADDR_PRIMARY)) a = LCD_ADDR_PRIMARY;
  else if (twi_begin(LCD_ADDR_FALLBACK)) a = LCD_ADDR_FALLBACK;
  if (a) twi_stop();
  if (!a) { present = false; return false; }
  addr_used = a;

  // HD44780 "initialization by instruction": works from any prior state.
  delay(50);
  bool ok = lcd_nibble(0x30);
  delayMicroseconds(4500);
  ok &= lcd_nibble(0x30);
  delayMicroseconds(4500);
  ok &= lcd_nibble(0x30);
  delayMicroseconds(150);
  ok &= lcd_nibble(0x20);                // switch to 4-bit mode
  ok &= lcd_cmd(0x28);                   // 4-bit, 2 lines, 5x8 font
  ok &= lcd_cmd(0x08);                   // display off
  ok &= lcd_cmd(0x01);                   // clear
  delayMicroseconds(2000);
  ok &= lcd_cmd(0x06);                   // entry mode: increment, no shift
  dispctl = 0x0C;
  ok &= lcd_cmd(dispctl);                // display on, cursor off
  present = ok;
  return ok;
}

bool    hal_lcd_present(void) { return present; }
uint8_t hal_lcd_addr(void)    { return addr_used; }

void hal_lcd_write(uint8_t col, uint8_t row, const char* s, uint8_t n) {
  if (!present || row >= LCD_ROWS || col >= LCD_COLS) return;
  if (n > LCD_COLS - col) n = LCD_COLS - col;
  if (!twi_begin(addr_used)) return;
  bool ok = put_byte(ddram(col, row), 0);   // set cursor address ...
  while (ok && n--) ok = put_byte((uint8_t)*s++, LCD_RS);   // ... then the whole run in one transaction
  twi_stop();
}

// Defines custom character `slot` (0..7): eight 5-bit pixel rows from `rows` (RAM). One I2C transaction, about 3.3 ms at 100 kHz.
// CGRAM writes move the address counter into CGRAM, so every later DDRAM write sets its own address first (all of them do).
#if ADIOS_GFX
// One pixel row of a custom character (a program streams the eight rows one OUT at a time, so no 8-byte buffer is needed).
void hal_lcd_glyph_row(uint8_t slot, uint8_t row, uint8_t bits) {
  if (!present || slot > 7 || row > 7) return;
  if (!twi_begin(addr_used)) return;
  if (put_byte((uint8_t)(0x40 | (slot << 3) | row), 0)) put_byte((uint8_t)(bits & 0x1F), LCD_RS);
  twi_stop();
}

void hal_lcd_glyph(uint8_t slot, const uint8_t* rows) {
  if (!present || slot > 7) return;
  if (!twi_begin(addr_used)) return;
  bool ok = put_byte((uint8_t)(0x40 | (slot << 3)), 0);
  for (uint8_t i = 0; ok && i < 8; i++) ok = put_byte((uint8_t)(rows[i] & 0x1F), LCD_RS);
  twi_stop();
}
#endif

void hal_lcd_cursor(bool on, uint8_t col, uint8_t row) {
  if (!present) return;
  if (on) {
    lcd_cmd(ddram(col, row));
    if (!cursor_on) { dispctl |= 0x02; lcd_cmd(dispctl); cursor_on = true; }
  } else if (cursor_on) {
    dispctl &= (uint8_t)~0x02;
    lcd_cmd(dispctl);
    cursor_on = false;
  }
}

#if ADIOS_DEBUG
uint16_t hal_lcd_i2c_soak(uint16_t n) {
  uint16_t bad = 0;
  if (!present) return 0;
  for (uint16_t i = 0; i < n; i++) {
    if (twi_begin(addr_used)) {
      if (!twi_put(LCD_BL)) bad++;       // backlight only: no visible effect
      twi_stop();
    } else bad++;
  }
  return bad;
}
#endif
