// AdiOS build-time configuration. Pin map = PHYSICALLY VERIFIED (see docs/HARDWARE.md).
#pragma once
#include <stdint.h>

#define ADIOS_VERSION_STR   "0.1.1"
#define ADIOS_VERSION_SHORT "0.1"
#define ADIOS_PROFILE_STR   "Core (phase 1.1)"

// Diagnostic build (python tools\build.py --debug): adds the LCD dump control byte 0x1F,
// `lcd dump` and `testout`. Production builds contain none of them.
#ifndef ADIOS_DEBUG
#define ADIOS_DEBUG 0
#endif
#if ADIOS_DEBUG
#define ADIOS_BUILD_TAG " [DEBUG]"
#else
#define ADIOS_BUILD_TAG ""
#endif

// Optional features (compile-time). Music: scheduler-backed melody player (`song` command).
#ifndef ADIOS_MUSIC
#define ADIOS_MUSIC 1
#endif

// ---- Default behaviour: quiet. Overridable at runtime (`alerts`, `sound`). ----
#define BOOT_SOUND_DEFAULT 0   // 1 = play boot chirp
#define ALERTS_DEFAULT     0   // 1 = red pulse + error beep on command errors

// ---- Pins (D8 and all others are deliberately left untouched: purpose unknown) ----
#define PIN_BUZZER     7
#define PIN_LED_RED    9
#define PIN_LED_GREEN  10

// ---- LCD (I2C backpack on A4/A5) ----
#define LCD_COLS          16
#define LCD_ROWS          2
#define LCD_ADDR_PRIMARY  0x27
#define LCD_ADDR_FALLBACK 0x3F
// I2C bus clock for the LCD: the RATED 100 kHz. The built-in driver sends a whole character run in
// one transaction, so 100 kHz is already fast enough (see docs/HARDWARE.md). Higher clocks are not
// supported: at 400 kHz the gap between characters (22 us) is below the HD44780's 37 us execution time.
#define LCD_I2C_HZ 100000UL
static_assert(LCD_I2C_HZ <= 100000UL, "LCD driver timing is only valid up to 100 kHz");

// ---- Serial / shell ----
#define SERIAL_BAUD     9600
#define SHELL_LINE_MAX  64      // includes terminating NUL -> 63 usable chars
#define SHELL_ARGV_MAX  8
#define SHELL_BYTES_PER_POLL 16 // bounded work per kernel_poll()

// ---- LCD message buffer ----
#define DISP_MSG_MAX    48

// ---- Buzzer ----
#define BUZZER_FREQ_HZ  2000

// ---- Stack watermarking ----
#define STACK_PAINT          0xA5
#define STACK_GUARD_RESERVE  64   // bytes below SP left unpainted when painting
#define STACK_GAP_WARN       256  // POST warns if free gap is below this

static_assert(SHELL_LINE_MAX >= 16 && SHELL_LINE_MAX <= 255, "shell line size");
static_assert(DISP_MSG_MAX < SHELL_LINE_MAX, "LCD message must fit in a shell line");
static_assert(PIN_BUZZER != PIN_LED_RED && PIN_BUZZER != PIN_LED_GREEN &&
              PIN_LED_RED != PIN_LED_GREEN, "pin map must be unique");
