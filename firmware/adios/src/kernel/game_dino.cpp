#include "game_dino.h"
#if ADIOS_ARCADE
#include <string.h>

static uint16_t rnd(DinoGame* g) {          // xorshift16: never 0
  uint16_t x = g->rng;
  x ^= (uint16_t)(x << 7); x ^= (uint16_t)(x >> 9); x ^= (uint16_t)(x << 8);
  g->rng = x ? x : 0xACE1;
  return g->rng;
}

void dino_init(DinoGame* g, uint16_t seed, uint16_t hi) {
  memset(g, 0, sizeof(*g));
  g->rng = seed ? seed : 0xACE1;
  g->hi = hi;
  g->state = DS_TITLE;
}

void dino_start(DinoGame* g) {
  g->ground = g->tall = 0;
  g->score = 0;
  g->air = 0;
  g->gap = 8;                                // a grace period before the first cactus
  g->grp_left = g->grp_tall = 0;
  g->frame = 0;
  g->state = DS_PLAY;
}

uint8_t dino_jump(DinoGame* g) {
  if (g->state != DS_PLAY || g->air) return 0;
  g->air = DINO_AIR;
  return DE_JUMP;
}

uint16_t dino_period_ms(const DinoGame* g) {
  uint16_t faster = g->score / 6;
  if (faster > 80) faster = 80;
  return (uint16_t)(150 - faster);
}

uint8_t dino_tick(DinoGame* g) {
  if (g->state != DS_PLAY) return 0;
  // 1. the world moves one column left; a new cell may enter on the right
  g->ground >>= 1;
  g->tall >>= 1;
  if (g->grp_left) {
    g->ground |= (uint16_t)1 << (DINO_COLS - 1);
    if (g->grp_tall) g->tall |= (uint16_t)1 << (DINO_COLS - 1);
    if (--g->grp_left == 0) g->gap = (uint8_t)(DINO_AIR + 2 + rnd(g) % 6);       // 7..12 empty columns (randomised spacing)
  } else if (g->gap) {
    g->gap--;
  } else {
    uint8_t maxw = g->score >= 150 ? 3 : 2;                                      // wider groups appear as the run goes on
    g->grp_left = (uint8_t)(1 + rnd(g) % maxw);
    g->grp_tall = (uint8_t)(rnd(g) & 1);
    g->ground |= (uint16_t)1 << (DINO_COLS - 1);
    if (g->grp_tall) g->tall |= (uint16_t)1 << (DINO_COLS - 1);
    if (--g->grp_left == 0) g->gap = (uint8_t)(DINO_AIR + 2 + rnd(g) % 6);
  }
  // 2. collision: only a dinosaur standing on the ground meets a cactus
  if (!g->air && ((g->ground >> DINO_COL) & 1)) {
    g->state = DS_OVER;
    if (g->score > g->hi) g->hi = g->score;
    return DE_HIT;
  }
  // 3. flight, score, animation
  if (g->air) g->air--;
  if (g->score < 65535) g->score++;
  g->frame ^= (uint8_t)(g->score & 1 ? 0 : 1);        // legs swap every second tick
  return 0;
}

static void put_num(char* dst, uint16_t v, uint8_t digits) {
  for (uint8_t i = digits; i-- > 0; v /= 10) dst[i] = (char)('0' + v % 10);
}

void dino_render(const DinoGame* g, char f[2][DINO_COLS]) {
  memset(f, ' ', 2 * DINO_COLS);
  if (g->state == DS_TITLE) {
    memcpy(f[0], "DINO RUN HI:", 12); put_num(&f[0][12], g->hi, 4);
    memcpy(f[1], "SPACE = START", 13);
    return;
  }
  for (uint8_t c = 0; c < DINO_COLS; c++)
    f[1][c] = (g->ground >> c) & 1 ? ((g->tall >> c) & 1 ? G_TALL : G_CACTUS) : G_GROUND;
  uint8_t glyph = g->state == DS_OVER ? G_DEAD : g->air ? G_JUMP : (g->frame ? G_RUN_B : G_RUN_A);
  f[g->air ? 0 : 1][DINO_COL] = (char)glyph;
  if (g->state == DS_PLAY) {
    put_num(&f[0][DINO_COLS - 5], g->score, 5);
  } else {
    memcpy(f[0], "GAME OVER", 9);
    f[0][DINO_COLS - 1] = G_DEAD;
    f[1][0] = 'S'; f[1][1] = ':'; put_num(&f[1][2], g->score, 5);
    memcpy(&f[1][7], " HI:", 4); put_num(&f[1][11], g->hi, 5);
  }
}
#endif
