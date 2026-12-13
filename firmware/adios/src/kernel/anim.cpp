#include "anim.h"
#if ADIOS_ARCADE
#include "arcade.h"
#include "../hal/hal.h"
#include "../drivers/display.h"
#include <avr/pgmspace.h>
#include <string.h>

// Glyph banks (5x8 pixels, bit 4 = leftmost). At most 4 glyphs per animation so that the upload (3.3 ms each) fits one callback.
static const uint8_t g_ball[2][8] PROGMEM = { { 0x00, 0x0E, 0x1F, 0x1F, 0x0E, 0x00, 0x00, 0x00 }, { 0x00, 0x00, 0x00, 0x0E, 0x1F, 0x1F, 0x0E, 0x00 } };
static const uint8_t g_bar[4][8] PROGMEM = {
  { 0x00, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x00 }, { 0x00, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00 },
  { 0x00, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x00 }, { 0x00, 0x1E, 0x1E, 0x1E, 0x1E, 0x1E, 0x1E, 0x00 } };
static const uint8_t g_spin[4][8] PROGMEM = {
  { 0x00, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00 }, { 0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00, 0x00 },
  { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00 }, { 0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00, 0x00 } };
static const uint8_t g_walk[2][8] PROGMEM = {
  { 0x0E, 0x0E, 0x04, 0x1F, 0x04, 0x0A, 0x0A, 0x11 }, { 0x0E, 0x0E, 0x04, 0x1F, 0x04, 0x04, 0x04, 0x0A } };
static const uint8_t g_heart[2][8] PROGMEM = {
  { 0x00, 0x00, 0x0A, 0x1F, 0x0E, 0x04, 0x00, 0x00 }, { 0x0A, 0x1F, 0x1F, 0x1F, 0x0E, 0x04, 0x00, 0x00 } };
static const uint8_t g_logo[2][8] PROGMEM = {
  { 0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F, 0x00 }, { 0x04, 0x0E, 0x1F, 0x0E, 0x04, 0x00, 0x00, 0x00 } };

static void load(const uint8_t (*bank)[8], uint8_t n) { for (uint8_t i = 0; i < n; i++) gfx_glyph(i, bank[i]); }
static void text_P(uint8_t col, uint8_t row, const char* p) { for (char c; (c = (char)pgm_read_byte(p++)); col++) gfx_cell(col, row, (uint8_t)c); }

// ---- the eight animations: init() uploads glyphs once, frame(n) draws frame n (0..255, wraps) into the cell buffer
static void i_runner(void) { gfx_glyph(0, arcade_glyphs[G_RUN_A]); gfx_glyph(1, arcade_glyphs[G_RUN_B]); }
static void f_runner(uint8_t n) { for (uint8_t c = 0; c < 16; c++) gfx_cell(c, 1, 0x5F); gfx_cell((uint8_t)(n % 20) < 16 ? (uint8_t)(n % 20) : 15, 1, (uint8_t)(n & 1)); }
static void i_ball(void) { load(g_ball, 2); }
static void f_ball(uint8_t n) {
  uint8_t p = n % 30, x = p < 15 ? p : (uint8_t)(29 - p);                         // triangle wave across the screen
  static const uint8_t h[6] PROGMEM = { 0, 1, 2, 3, 2, 1 };                        // bounce heights: 0 top-high .. 3 bottom-low
  uint8_t k = pgm_read_byte(&h[(n / 2) % 6]);
  gfx_cell(x, k >> 1, (uint8_t)(k & 1));
}
static void i_bar(void) { load(g_bar, 4); }
static void f_bar(uint8_t n) {
  uint8_t p = n % 96; if (p > 80) p = 80;                                          // 80 steps (16 cells x 5 columns), then a pause
  text_P(0, 0, PSTR("LOADING"));
  gfx_cell(13, 0, (uint8_t)('0' + (p * 5 / 4) / 100)); gfx_cell(14, 0, (uint8_t)('0' + (p * 5 / 4) / 10 % 10)); gfx_cell(15, 0, (uint8_t)('0' + (p * 5 / 4) % 10));
  for (uint8_t c = 0; c < 16; c++) gfx_cell(c, 1, c < p / 5 ? 0xFF : c == p / 5 && p % 5 ? (uint8_t)(p % 5 - 1) : ' ');
}
static void i_spin(void) { load(g_spin, 4); }
static void f_spin(uint8_t n) { text_P(4, 1, PSTR("WORKING")); gfx_cell(7, 0, (uint8_t)(n & 3)); }
static void i_walk(void) { load(g_walk, 2); }
static void f_walk(uint8_t n) { gfx_cell((uint8_t)((n / 2) % 16), 1, (uint8_t)((n / 2) & 1)); }
static void i_heart(void) { load(g_heart, 2); }
static void f_heart(uint8_t n) {
  uint8_t p = n % 12;                                                              // lub-dub, then rest
  gfx_cell(7, 0, (uint8_t)(p == 1 || p == 3));
  text_P(4, 1, PSTR("BPM 72"));
}
static void i_wave(void) { }                                                       // glyphs are computed per frame
static uint8_t half;                      // 0 / 1: which half of the frame this callback does (see anim_run)
static void f_wave(uint8_t n) {
  // 4 cells make one period of 20 pixels; the phase moves one pixel per frame, so all four glyphs are rebuilt every frame: two per
  // callback (2 x 3.3 ms), the cells always show glyph c&3, so nothing else is written.
  uint8_t phase = n % 20, rows[8];
  static const uint8_t y[20] PROGMEM = { 4, 3, 2, 1, 1, 1, 2, 3, 4, 5, 6, 7, 7, 7, 6, 5, 4, 4, 4, 4 };
  for (uint8_t g = (uint8_t)(half * 2); g < half * 2 + 2; g++) {
    memset(rows, 0, 8);
    for (uint8_t col = 0; col < 5; col++) rows[pgm_read_byte(&y[(phase + g * 5 + col) % 20]) ] |= (uint8_t)(0x10 >> col);
    hal_lcd_glyph(g, rows);
  }
  for (uint8_t c = 0; c < 16; c++) gfx_cell(c, 1, (uint8_t)(c & 3));
  for (uint8_t c = 0; c < 16; c++) gfx_cell(c, 0, (uint8_t)((c + 2) & 3));
}
static void i_logo(void) { load(g_logo, 2); }
static void f_logo(uint8_t n) {
  text_P(5, 0, PSTR("AdiOS"));
  text_P(2, 1, PSTR("ARDUINO UNO"));
  uint8_t p = n % 22; if (p < 16) gfx_cell(p, 0, 1);                               // a spark sweeps the top row
  gfx_cell(1, 0, 0); gfx_cell(14, 0, 0);                                           // frame ends
}

struct Anim { const char* name; uint8_t period; void (*init)(void); void (*frame)(uint8_t); };
static const char a0[] PROGMEM = "runner", a1[] PROGMEM = "ball", a2[] PROGMEM = "loading", a3[] PROGMEM = "spinner",
                  a4[] PROGMEM = "walker", a5[] PROGMEM = "heart", a6[] PROGMEM = "wave", a7[] PROGMEM = "logo";
static const Anim anims[ANIM_COUNT] PROGMEM = {
  { a0, 5, i_runner, f_runner }, { a1, 5, i_ball, f_ball }, { a2, 4, i_bar, f_bar }, { a3, 6, i_spin, f_spin },
  { a4, 7, i_walk, f_walk }, { a5, 6, i_heart, f_heart }, { a6, 5, i_wave, f_wave }, { a7, 5, i_logo, f_logo },
};
#define PERIOD_UNIT 20            // period field x 20 ms: 100 ms for 5

const char* anim_name(uint8_t id) { return id < ANIM_COUNT ? (const char*)pgm_read_word(&anims[id].name) : 0; }
int8_t anim_find(const char* name) {
  for (uint8_t i = 0; i < ANIM_COUNT; i++) if (!strcmp_P(name, anim_name(i))) return (int8_t)i;
  return -1;
}

// Task state: u[0] = animation id, u[1] = frame counter, u[2] = 0 until the glyphs are uploaded.
int8_t anim_start(Tcb* t, uint16_t id, uint16_t, uint32_t now) {
  if (id >= ANIM_COUNT) return SCHED_E_ARG;
  if (!gfx_begin()) return SCHED_E_BUSY;                    // no LCD, or a game / another animation owns it
  t->u[0] = (uint8_t)id; t->u[1] = 0; t->u[2] = 0; t->u[3] = 0;
  sched_sleep(t, 0, now);
  return SCHED_OK;
}

void anim_stop(Tcb*) { gfx_end(); }
uint32_t anim_info(const Tcb* t) { return t->u[0]; }

void anim_run(Tcb* t, uint32_t now) {
  void (*init)(void) = (void (*)(void))pgm_read_word(&anims[t->u[0]].init);
  void (*frame)(uint8_t) = (void (*)(uint8_t))pgm_read_word(&anims[t->u[0]].frame);
  if (!t->u[2]) { init(); t->u[2] = 1; sched_sleep_periodic(t, now, 20); return; }   // glyph upload gets a callback of its own (<= 4 x 3.3 ms)
  // A frame takes two scheduler turns: row 0 is drawn and flushed, then row 1 (a full repaint is ~13 ms, over half of the 20 ms limit).
  half = t->u[3];
  if (!half) gfx_clear();
  frame(t->u[1]);
  gfx_flush_row(half);
  if (!half) { t->u[3] = 1; return; }                          // ready again at once: the second row next turn
  t->u[3] = 0; t->u[1]++;
  sched_sleep_periodic(t, now, (uint16_t)(pgm_read_byte(&anims[t->u[0]].period) * PERIOD_UNIT));
}
#endif
