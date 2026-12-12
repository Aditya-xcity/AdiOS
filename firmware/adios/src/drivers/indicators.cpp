#include "indicators.h"
#include "../hal/hal.h"
#include <avr/pgmspace.h>

// ---------------------------------------------------------------- LEDs
struct Led {
  LedMode  mode;
  uint16_t period;       // BLINK half-period in ms
  uint32_t start;        // pattern phase origin
  uint32_t pulse_start;
  uint16_t pulse_ms;
  bool     pulsing;
  bool     lit;
};
static Led leds[HAL_LED_COUNT];

void led_set(uint8_t id, LedMode mode, uint16_t period_ms) {
  if (id >= HAL_LED_COUNT) return;
  leds[id].mode = mode;
  leds[id].period = period_ms ? period_ms : 500;
  leds[id].start = hal_millis();
}
LedMode  led_mode(uint8_t id)   { return id < HAL_LED_COUNT ? leds[id].mode : LED_OFF; }
uint16_t led_period(uint8_t id) { return id < HAL_LED_COUNT ? leds[id].period : 0; }

void led_pulse(uint8_t id, uint16_t ms) {
  if (id >= HAL_LED_COUNT) return;
  leds[id].pulsing = true;
  leds[id].pulse_start = hal_millis();
  leds[id].pulse_ms = ms;
}

static bool led_wanted(Led& l, uint32_t now) {
  if (l.pulsing) {
    if (!time_elapsed(now, l.pulse_start, l.pulse_ms)) return true;
    l.pulsing = false;
  }
  uint32_t t = now - l.start;
  switch (l.mode) {
    case LED_ON:        return true;
    case LED_BLINK:     return (t % ((uint32_t)l.period * 2)) < l.period;
    case LED_HEARTBEAT: { uint16_t ph = (uint16_t)(t % 1000UL);        // lub-dub
                          return ph < 80 || (ph >= 160 && ph < 240); }
    default:            return false;
  }
}

#if ADIOS_BUZZER
// -------------------------------------------------------------- buzzer
struct BzStep { uint16_t freq; uint16_t ms; };   // ms == 0 terminates; freq == 0 is silence

static const BzStep pat_beep[]  PROGMEM = { {BUZZER_FREQ_HZ, 120}, {0, 0} };
static const BzStep pat_boot[]  PROGMEM = { {1000, 80}, {0, 40}, {2000, 120}, {0, 0} };
static const BzStep pat_error[] PROGMEM = { {400, 150}, {0, 60}, {300, 250}, {0, 0} };
// Diagnostic for the unverified buzzer type: three square-wave pitches, then a steady DC level.
// freq 0xFFFF means "DC high". A passive buzzer changes pitch; an active one tends to sound the
// same (its own oscillator) or only change in roughness.
#define BZ_DC 0xFFFF
static const BzStep pat_diag[]  PROGMEM = { {440, 700}, {0, 300}, {880, 700}, {0, 300},
                                            {1320, 700}, {0, 300}, {BZ_DC, 700}, {0, 0} };

static bool     bz_enabled = true;
static bool     bz_tone = true;
static bool     bz_diag;             // diagnostic pattern forces tone() for the pitched steps
static bool     bz_playing;
static uint8_t  bz_owner = BZ_OWNER_NONE;
#if ADIOS_DEBUG
static bool     bz_mute;
#define BZ_HW(x) do { if (!bz_mute) { x; } } while (0)
#else
#define BZ_HW(x) x
#endif
static const BzStep* bz_cur;
static uint32_t bz_start;
static uint16_t bz_ms;

static void bz_stop(void) {
  bz_playing = false;
  bz_diag = false;
  if (bz_owner == BZ_OWNER_PATTERN) bz_owner = BZ_OWNER_NONE;
  BZ_HW(hal_buzzer_silence());
}

#define BZ_NEXT() bz_cur++
static void bz_apply(void) {
  uint16_t ms = pgm_read_word(&bz_cur->ms);
  uint16_t f  = pgm_read_word(&bz_cur->freq);
  if (ms == 0) { bz_stop(); return; }
  bz_ms = ms;
  bz_start = hal_millis();
  if (f == 0) BZ_HW(hal_buzzer_silence());
  else if (f == BZ_DC) BZ_HW(hal_buzzer_dc(true));
  else if (bz_tone || bz_diag) BZ_HW(hal_buzzer_tone(f));
  else BZ_HW(hal_buzzer_dc(true));
}

bool buzzer_play(BuzzPattern p) {
  if (!bz_enabled) return false;
  if (bz_owner != BZ_OWNER_NONE && bz_owner != BZ_OWNER_PATTERN) return false;   // a song holds the buzzer
  bz_owner = BZ_OWNER_PATTERN;
  bz_diag = (p == BZ_DIAG);
  switch (p) {
    case BZ_BOOT:  bz_cur = pat_boot;  break;
    case BZ_ERROR: bz_cur = pat_error; break;
    case BZ_DIAG:  bz_cur = pat_diag;  break;
    default:       bz_cur = pat_beep;  break;
  }
  bz_playing = true;
  bz_apply();
  return true;
}

bool buzzer_note(uint8_t who, uint16_t hz) {
  if (!bz_enabled) return false;
  if (bz_owner == BZ_OWNER_PATTERN || (bz_owner != BZ_OWNER_NONE && bz_owner != who)) return false;
  bz_owner = who;
  if (hz) BZ_HW(hal_buzzer_tone(hz)); else BZ_HW(hal_buzzer_silence());
  return true;
}

void buzzer_release(uint8_t who) {
  if (bz_owner != who) return;
  bz_owner = BZ_OWNER_NONE;
  BZ_HW(hal_buzzer_silence());
}

uint8_t buzzer_owner(void) { return bz_owner; }

#if ADIOS_DEBUG
void buzzer_test_mute(bool on) { bz_mute = on; if (on) hal_buzzer_silence(); }
#endif

void buzzer_set_enabled(bool on) {
  bz_enabled = on;
  if (!on) { bz_owner = BZ_OWNER_NONE; bz_stop(); }     // sound off silences everything, whoever held it
}
bool buzzer_enabled(void)        { return bz_enabled; }
void buzzer_set_tone_mode(bool t) { bz_stop(); bz_tone = t; }
bool buzzer_tone_mode(void)      { return bz_tone; }
#else   // ADIOS_BUZZER == 0: profile without sound. Same API, nothing is ever driven.
bool    buzzer_play(BuzzPattern) { return false; }
bool    buzzer_note(uint8_t, uint16_t) { return false; }
void    buzzer_release(uint8_t) {}
uint8_t buzzer_owner(void) { return BZ_OWNER_NONE; }
#if ADIOS_DEBUG
void    buzzer_test_mute(bool) {}
#endif
void    buzzer_set_enabled(bool) {}
bool    buzzer_enabled(void) { return false; }
void    buzzer_set_tone_mode(bool) {}
bool    buzzer_tone_mode(void) { return false; }
#define bz_stop() ((void)0)
#define bz_playing false
#define bz_start 0
#define bz_ms 0
#define bz_apply() ((void)0)
#define BZ_NEXT() ((void)0)
#endif

// ---------------------------------------------------------------- core
void indicators_init(void) {
  for (uint8_t i = 0; i < HAL_LED_COUNT; i++) {
    leds[i].mode = LED_OFF;
    leds[i].period = 500;
    leds[i].lit = false;
    hal_led_write(i, false);
  }
  bz_stop();
}

void indicators_poll(void) {
  uint32_t now = hal_millis();
  for (uint8_t i = 0; i < HAL_LED_COUNT; i++) {
    bool want = led_wanted(leds[i], now);
    if (want != leds[i].lit) {
      leds[i].lit = want;
      hal_led_write(i, want);
    }
  }
  if (bz_playing && time_elapsed(now, bz_start, bz_ms)) {
    BZ_NEXT();
    bz_apply();
  }
}
