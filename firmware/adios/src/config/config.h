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

// Buzzer driver (patterns, ownership, tone). 0 = profile without sound; the API stays, nothing is driven.
#ifndef ADIOS_BUZZER
#define ADIOS_BUZZER 1
#endif

// alloc / free / blocks shell commands (pool diagnostics). 0 in the external-memory profile to save flash.
#ifndef ADIOS_POOLCMDS
#define ADIOS_POOLCMDS 1
#endif

// External memory (virtual-memory manager, link protocol, xmem). Host-tested and linked into the firmware when 1.
#ifndef ADIOS_VM
#define ADIOS_VM 0
#endif
// AdiScript interpreter (phase 4): line-numbered BASIC-style programs stored in EEPROM, run as a scheduler task.
#ifndef ADIOS_LANG
#define ADIOS_LANG 0
#endif

// Virtual CPU (phase 5): needs ADIOS_VM (its 64 KB address space is the laptop's memory behind the page cache).
#ifndef ADIOS_CPU
#define ADIOS_CPU 0
#endif
// Arcade (phase 10): LCD graphics engine (custom characters), `game dino`, `anim`. Needs ADIOS_BUZZER for optional sound effects.
#ifndef ADIOS_ARCADE
#define ADIOS_ARCADE 0
#endif
// LCD graphics API (gfx_*, custom characters) without the native games: used by the arcade profile and by the CPU "apps" profile,
// where games are AdiCPU-8 programs that draw through ports 5..10 (docs/APPS.md).
#ifndef ADIOS_GFX
#define ADIOS_GFX ADIOS_ARCADE
#endif
// `vmstat` (page-cache and link statistics). 0 in the CPU graphics profile to make room for the LCD ports.
#ifndef ADIOS_VMSTAT
#define ADIOS_VMSTAT 1
#endif
// Measurement build (tools/build.py --appstats): CPU applications print instructions, flushes, cache hits/misses and key->LCD latency at Esc.
// It also drops the `cpu` trainer command (ADIOS_CPUTRAIN=0) to stay inside the flash limit; the build meant for playing has neither change.
#ifndef ADIOS_APPSTATS
#define ADIOS_APPSTATS 0
#endif
#ifndef ADIOS_CPUTRAIN
#define ADIOS_CPUTRAIN 1
#endif
// The x* memory-inspection commands (xalloc, xfree, xls, xwrite, xread, xsum, membench). 0 in the CPU profile to save flash.
#ifndef ADIOS_XCMDS
#define ADIOS_XCMDS 1
#endif

// Link tuning (docs/LINK_PROTOCOL.md). The fast rate is NEGOTIATED; 9600 is always the fallback.
#define LINK_FAST_BAUD       250000UL
#define LINK_TIMEOUT_MS      1000       // per attempt; host stalls of up to 1.4 s were measured, so a single miss is not a failure
#define LINK_ATTEMPTS        3          // bounded retries (same sequence number each time)
#define LINK_NEGOTIATE_MS    400        // waiting for a baud ACK from a terminal that may not be a bridge
#define LINK_SWITCH_MS       60         // quiet time after switching, so the host has switched too
#define LINK_YIELD_MIN_GAP   260        // bytes of free stack below which a waiting transaction does no scheduler/LCD work
#define LINK_PING_MS         1000       // keep-alive when the link is idle
#define LINK_PING_TIMEOUT_MS 300
#define LINK_PING_FAILS      3          // consecutive missed pings before falling back to 9600
#ifndef LINK_CACHE_FRAMES
#define LINK_CACHE_FRAMES    4          // page frames taken from the shared pool (6 in the CPU graphics profile: a game needs the cache)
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

// The last EEPROM bytes are reserved for application settings (the Dino high score); the AdiScript store stops before them.
#define EEPROM_RESERVED 4

// ---- Watchdog (phase 8) ----
// Every wait loop that can last longer than a main-loop pass kicks it (kernel_poll, print_yield, xmem_yield). 4 s = longer than the
// longest legitimate blocking path (a link transaction: 3 attempts x 1 s, each of which also kicks it).

// ---- Stack watermarking ----
#define STACK_PAINT          0xA5
#define STACK_GUARD_RESERVE  64   // bytes below SP left unpainted when painting
#define STACK_GAP_WARN       256  // POST warns if free gap is below this

static_assert(SHELL_LINE_MAX >= 16 && SHELL_LINE_MAX <= 255, "shell line size");
static_assert(DISP_MSG_MAX < SHELL_LINE_MAX, "LCD message must fit in a shell line");
static_assert(PIN_BUZZER != PIN_LED_RED && PIN_BUZZER != PIN_LED_GREEN &&
              PIN_LED_RED != PIN_LED_GREEN, "pin map must be unique");
