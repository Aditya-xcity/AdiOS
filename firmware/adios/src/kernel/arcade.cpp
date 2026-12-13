#include "arcade.h"
#if ADIOS_ARCADE
#include "game_dino.h"
#include "pool.h"
#include "syscall.h"
#include "../hal/hal.h"
#include "../drivers/display.h"
#include "../drivers/indicators.h"
#include "../shell/shell.h"
#include <avr/pgmspace.h>

// Custom characters (5x8 pixels, bit 4 = leftmost). Drawn for this project; row 7 of the sprites is the floor line.
const uint8_t arcade_glyphs[G_COUNT][8] PROGMEM = {
  { 0x07, 0x05, 0x07, 0x16, 0x1F, 0x0E, 0x0A, 0x1B },   // G_RUN_A: head, eye, body, legs apart
  { 0x07, 0x05, 0x07, 0x16, 0x1F, 0x0E, 0x0A, 0x1F },   // G_RUN_B: other foot down
  { 0x07, 0x05, 0x07, 0x16, 0x1F, 0x0E, 0x0A, 0x00 },   // G_JUMP: legs tucked, no floor
  { 0x07, 0x0B, 0x07, 0x16, 0x1F, 0x0E, 0x0A, 0x1B },   // G_DEAD: crossed eye
  { 0x04, 0x05, 0x15, 0x15, 0x17, 0x0E, 0x04, 0x1F },   // G_CACTUS
  { 0x04, 0x15, 0x15, 0x17, 0x0E, 0x04, 0x04, 0x1F },   // G_TALL
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F },   // G_GROUND: floor line
};

#define TICK_MS        20       // task period: input and drawing granularity
#define OVER_LOCK_MS   600      // a restart key is ignored this long after a crash (so the last jump does not restart the run)
#define EE_MAGIC       0xD1

struct Ctx {
  DinoGame g;
  uint32_t next;       // next game tick (PLAY) / earliest restart (OVER)
  uint8_t  glyph;      // glyphs uploaded so far
  uint8_t  dirty;
  uint8_t  mute;
  uint8_t  jump_buf;   // a jump pressed in the air is performed on landing (cleared every tick)
};
static_assert(sizeof(Ctx) <= 32, "game state must fit one pool block");

static uint8_t g_pid, g_handle;

static Ctx* ctx(void) { return g_pid ? (Ctx*)pool_data(g_pid, g_handle, sizeof(Ctx)) : 0; }
bool arcade_active(void) { return g_pid != 0; }

// ---- high score: [magic][lo][hi][lo^hi^magic] in the last 4 EEPROM bytes (the AdiScript store stops before them)
static uint16_t hi_load(void) {
  uint16_t a = (uint16_t)(hal_eeprom_size() - EEPROM_RESERVED);
  uint8_t m = 0, lo = 0, hi = 0, x = 0;
  hal_eeprom_read(a, &m); hal_eeprom_read(a + 1, &lo); hal_eeprom_read(a + 2, &hi); hal_eeprom_read(a + 3, &x);
  return (m == EE_MAGIC && x == (uint8_t)(lo ^ hi ^ m)) ? (uint16_t)(lo | (hi << 8)) : 0;
}
static void hi_save(uint16_t v) {
  uint16_t a = (uint16_t)(hal_eeprom_size() - EEPROM_RESERVED);
  hal_eeprom_update(a, EE_MAGIC); hal_eeprom_update(a + 1, (uint8_t)v); hal_eeprom_update(a + 2, (uint8_t)(v >> 8));
  hal_eeprom_update(a + 3, (uint8_t)(EE_MAGIC ^ (uint8_t)v ^ (uint8_t)(v >> 8)));
}

static void draw(Ctx* c) {
  char f[2][DINO_COLS];
  dino_render(&c->g, f);
  for (uint8_t r = 0; r < 2; r++) for (uint8_t k = 0; k < DINO_COLS; k++) gfx_cell(k, r, (uint8_t)f[r][k]);
  gfx_flush();
  c->dirty = 0;
}

static void sfx(Ctx* c, BuzzPattern p) { if (!c->mute) buzzer_play(p); }

int8_t arcade_start(Tcb* t, uint16_t game, uint16_t flags, uint32_t now) {
  if (game != GAME_DINO || g_pid) return SCHED_E_ARG;
  int16_t h = sys_alloc(sizeof(Ctx));
  if (h < 0) return SCHED_E_NOMEM;
  if (!gfx_begin()) { sys_free((uint8_t)h); return SCHED_E_BUSY; }        // no LCD, or something else owns it
  g_pid = t->pid; g_handle = (uint8_t)h;
  Ctx* c = ctx();
  dino_init(&c->g, (uint16_t)(hal_micros() ^ (hal_micros() >> 16)), hi_load());
  c->next = now; c->glyph = 0; c->dirty = 1; c->mute = (uint8_t)(flags & 1); c->jump_buf = 0;
  sched_sleep(t, 0, now);
  return SCHED_OK;
}

void arcade_stop(Tcb*) {
  Ctx* c = ctx();
  if (c) {
    uint16_t hi = c->g.hi;
    if (hi > hi_load()) hi_save(hi);
  }
  g_pid = 0;
  gfx_end();
}

uint32_t arcade_info(const Tcb*) { Ctx* c = ctx(); return c ? c->g.score : 0; }

void arcade_run(Tcb* t, uint32_t now) {
  Ctx* c = ctx();
  if (!c) { sched_exit(t); return; }
  if (c->glyph < G_COUNT) {                                  // upload two characters per callback (3.3 ms each): bounded work
    for (uint8_t i = 0; i < 2 && c->glyph < G_COUNT; i++, c->glyph++) gfx_glyph(c->glyph, arcade_glyphs[c->glyph]);
    c->dirty = 1;
  } else if (c->g.state == DS_PLAY && (int32_t)(now - c->next) >= 0) {
    uint8_t ev = dino_tick(&c->g);
    if (c->jump_buf && !c->g.air && c->g.state == DS_PLAY && dino_jump(&c->g)) sfx(c, BZ_BEEP);   // a jump pressed in the air happens on landing
    c->jump_buf = 0;
    c->next += dino_period_ms(&c->g);
    if ((int32_t)(now - c->next) > 200) c->next = now;       // never try to catch up a long stall
    if (ev & DE_HIT) { sfx(c, BZ_ERROR); c->next = now + OVER_LOCK_MS; }
    c->dirty = 1;
  }
  if (c->dirty) draw(c);
  sched_sleep_periodic(t, now, TICK_MS);
}

void arcade_key(uint8_t c8) {
  Ctx* c = ctx();
  if (!c) return;
  if (c8 == K_ESC || c8 == K_CTRL_C) {
    uint8_t pid = g_pid;
    sched_kill(pid);                                         // stop hook: save, give the LCD back
    shell_notify(pid, NOTE_GAME_DONE);
    return;
  }
  bool jump = c8 == ' ' || c8 == K_UP;
  bool enter = c8 == '\r' || c8 == '\n';
  uint32_t now = hal_millis();
  if (c->g.state == DS_TITLE) {
    if (jump || enter) { dino_start(&c->g); c->next = now + dino_period_ms(&c->g); c->dirty = 1; }
  } else if (c->g.state == DS_OVER) {
    if ((enter || jump) && (int32_t)(now - c->next) >= 0) { dino_start(&c->g); c->next = now + dino_period_ms(&c->g); c->dirty = 1; }
  } else if (jump) {
    if (dino_jump(&c->g)) { sfx(c, BZ_BEEP); c->dirty = 1; }  // takes effect at once; drawn at the next 20 ms callback
    else c->jump_buf = 1;
  }
}
#endif
