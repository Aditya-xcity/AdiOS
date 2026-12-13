// Host tests for the Dino Run game logic (phase 10).
// SOURCES: ../../firmware/adios/src/kernel/game_dino.cpp
// DEFINES: ADIOS_ARCADE=1
#include <cstdio>
#include <cstring>
#include <string>
#include "game_dino.h"

static int fails, total;
#define CHECK(c) do { total++; if (!(c)) { fails++; if (fails < 20) std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::string row(const char f[2][DINO_COLS], int r) { return std::string(f[r], DINO_COLS); }

static void state_machine() {
  DinoGame g; dino_init(&g, 1, 123);
  CHECK(g.state == DS_TITLE && g.hi == 123);
  CHECK(dino_jump(&g) == 0 && dino_tick(&g) == 0);              // nothing happens on the title screen
  dino_start(&g);
  CHECK(g.state == DS_PLAY && g.score == 0 && g.air == 0 && g.ground == 0);
  CHECK(dino_jump(&g) == DE_JUMP && g.air == DINO_AIR);
  CHECK(dino_jump(&g) == 0);                                    // no double jump in the air
  for (int i = 0; i < DINO_AIR; i++) dino_tick(&g);
  CHECK(g.air == 0);                                            // lands automatically after DINO_AIR ticks
  CHECK(dino_jump(&g) == DE_JUMP);                              // and can jump again
}

static void collisions() {
  DinoGame g; dino_init(&g, 7, 0); dino_start(&g);
  g.gap = 99;                                                   // no random spawns: hand-placed cactus only
  g.ground = (uint16_t)1 << (DINO_COL + 1);                     // one cell from the dinosaur
  CHECK(dino_tick(&g) == DE_HIT && g.state == DS_OVER);         // a standing dinosaur is hit when it arrives
  DinoGame h; dino_init(&h, 7, 0); dino_start(&h); h.gap = 99;
  h.ground = (uint16_t)1 << (DINO_COL + 1);
  dino_jump(&h);
  CHECK(dino_tick(&h) == 0 && h.state == DS_PLAY);              // airborne: passes over
  DinoGame k; dino_init(&k, 7, 0); dino_start(&k); k.gap = 99;
  k.ground = (uint16_t)1 << (DINO_COL + 2);                     // two cells away: still safe on the ground
  CHECK(dino_tick(&k) == 0);
  CHECK(dino_tick(&k) == DE_HIT);                               // arrives one tick later
  CHECK(dino_tick(&k) == 0 && k.state == DS_OVER);              // a finished game stops moving
  uint16_t s = k.score; dino_tick(&k); CHECK(k.score == s);
}

static void scores_and_speed() {
  DinoGame g; dino_init(&g, 3, 50); dino_start(&g);
  g.gap = 200;
  for (int i = 0; i < 40; i++) dino_tick(&g);
  CHECK(g.score == 40 && g.hi == 50);
  CHECK(dino_period_ms(&g) == 150 - 40 / 6);
  g.score = 2000; CHECK(dino_period_ms(&g) == 70);              // difficulty is capped
  g.score = 0;    CHECK(dino_period_ms(&g) == 150);
  g.state = DS_PLAY; g.score = 60; g.air = 0; g.gap = 0; g.grp_left = 0; g.ground = 0;
  for (int i = 0; i < 40 && g.state == DS_PLAY; i++) dino_tick(&g);   // dies at some point without input
  CHECK(g.state == DS_OVER && g.hi >= g.score);                 // the high score follows the final score
  uint16_t hi = g.hi; dino_start(&g); CHECK(g.hi == hi && g.score == 0);   // restart keeps it
  DinoGame m; dino_init(&m, 3, 0); dino_start(&m); m.score = 65535; m.gap = 99;
  dino_tick(&m); CHECK(m.score == 65535);                       // saturates instead of wrapping
}

// Reactive bot: jumps when a cactus is two columns ahead of the dinosaur. With the chosen constants it must survive,
// otherwise the course would be unfair; and the course must actually contain obstacles with varied spacing.
static void bot_survives_and_course_is_varied() {
  for (uint16_t seed = 1; seed <= 60; seed++) {
    DinoGame g; dino_init(&g, seed, 0); dino_start(&g);
    int last_spawn = -100; std::string gaps; bool varied = false; int first_gap = -1; int groups = 0, wide = 0;
    for (int t = 0; t < 4000 && g.state == DS_PLAY; t++) {
      if ((g.ground >> (DINO_COL + 2)) & 1) dino_jump(&g);
      uint16_t before = g.ground;
      dino_tick(&g);
      if ((g.ground & 0x8000) && !(before & 0x4000 ? 0 : 0)) {
        if (!((before >> 15) & 1) && t - last_spawn > 1) {      // a new group enters (not the continuation of a group)
          groups++;
          if (last_spawn >= 0) { int gap = t - last_spawn; if (first_gap < 0) first_gap = gap; else if (gap != first_gap) varied = true; }
          last_spawn = t;
        }
      }
      if (__builtin_popcount(g.ground & 0xFFFF) >= 3 && (g.ground & (g.ground >> 1) & (g.ground >> 2))) wide++;
    }
    CHECK(g.state == DS_PLAY);                                  // the bot survived 4000 ticks
    CHECK(groups > 100);
    CHECK(varied);                                              // spacing is randomised
    if (seed == 1) CHECK(wide > 0);                             // 3-wide groups occur after score 150
  }
}

static void spacing_rule() {
  // Between two groups there are always at least DINO_AIR + 2 empty columns.
  for (uint16_t seed = 1; seed <= 40; seed++) {
    DinoGame g; dino_init(&g, seed, 0); dino_start(&g);
    int empty_run = 99; bool seen = false; int min_gap = 99;
    for (int t = 0; t < 3000; t++) {
      g.air = DINO_AIR;                                         // keep it airborne: only the course is under test
      dino_tick(&g);
      bool cell = (g.ground >> 15) & 1;
      if (cell) { if (seen && empty_run > 0 && empty_run < min_gap) min_gap = empty_run; seen = true; empty_run = 0; }   // empty_run 0 = next cell of the same group
      else empty_run++;
    }
    CHECK(min_gap >= DINO_AIR + 2);
  }
}

static void rendering() {
  char f[2][DINO_COLS];
  DinoGame g; dino_init(&g, 1, 42);
  dino_render(&g, f);
  CHECK(row(f, 0) == "DINO RUN HI:0042" && row(f, 1).substr(0, 13) == "SPACE = START");
  dino_start(&g); g.gap = 99; g.ground = 0; g.score = 123;
  dino_render(&g, f);
  CHECK(f[1][DINO_COL] == G_RUN_A);                             // standing: row 1
  CHECK(row(f, 0).substr(11) == "00123");                       // score, five digits, right-aligned
  CHECK(f[1][0] == G_GROUND && f[1][15] == G_GROUND);
  g.ground = 1 << 9; g.tall = 1 << 9; g.air = 3;
  dino_render(&g, f);
  CHECK(f[0][DINO_COL] == G_JUMP && f[1][DINO_COL] == G_GROUND);   // in the air: row 0, ground cell below
  CHECK(f[1][9] == G_TALL);
  g.tall = 0; dino_render(&g, f); CHECK(f[1][9] == G_CACTUS);
  g.state = DS_OVER; g.air = 0; g.hi = 321; g.score = 123;
  dino_render(&g, f);
  CHECK(row(f, 0).substr(0, 9) == "GAME OVER" && f[0][DINO_COLS - 1] == G_DEAD);   // the dead dinosaur sits at the end of the title row
  CHECK(row(f, 1) == "S:00123 HI:00321");
  // every cell is printable ASCII or a defined custom character
  for (int r = 0; r < 2; r++) for (int c = 0; c < DINO_COLS; c++) CHECK((f[r][c] >= 0 && f[r][c] < G_COUNT) || (f[r][c] >= 0x20 && f[r][c] < 0x7F));
}

static void animation_and_determinism() {
  DinoGame a, b; dino_init(&a, 9, 0); dino_init(&b, 9, 0); dino_start(&a); dino_start(&b);
  int toggles = 0; uint8_t prev = a.frame;
  for (int i = 0; i < 200; i++) { dino_tick(&a); dino_tick(&b); if (a.state != DS_PLAY) break; toggles += a.frame != prev; prev = a.frame; CHECK(a.ground == b.ground && a.rng == b.rng); }
  CHECK(toggles >= 2 || a.state != DS_PLAY);                    // the legs alternate
  DinoGame c; dino_init(&c, 0, 0); CHECK(c.rng != 0);           // a zero seed is replaced (xorshift would stick at 0)
}

int main() {
  state_machine(); collisions(); scores_and_speed(); bot_survives_and_course_is_varied(); spacing_rule(); rendering(); animation_and_determinism();
  std::printf("%d/%d dino checks passed\n", total - fails, total);
  return fails ? 1 : 0;
}
