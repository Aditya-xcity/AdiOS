// Dino Run: game logic for the 16x2 LCD (phase 10). Pure C++ (no Arduino dependency): host-tested, including a
// reactive "bot" that must be able to survive the generated obstacle course with the chosen constants.
//
// Geometry: 16 columns x 2 rows. The dinosaur stands in column DINO_COL, on the ground (row 1) or in the air (row 0).
// Cacti are cells of row 1 that move one column to the left per game tick. All state is two 16-bit column masks plus a
// few bytes, so a whole game is about 20 bytes. A jump lasts DINO_AIR ticks (collision checks while airborne are skipped).
// The caller owns timing (dino_period_ms) and drawing (dino_render); nothing here blocks or sleeps.
#pragma once
#include <stdint.h>

#define DINO_COLS  16
#define DINO_COL   2          // the dinosaur's column
#define DINO_AIR   5          // ticks a jump keeps the dinosaur in the air

enum { DS_TITLE = 0, DS_PLAY, DS_OVER };
enum { DE_JUMP = 1, DE_HIT = 2 };     // events returned by dino_tick / dino_jump

// Custom character codes used by dino_render (glyph data lives with the glue code).
enum { G_RUN_A = 0, G_RUN_B, G_JUMP, G_DEAD, G_CACTUS, G_TALL, G_GROUND, G_COUNT };

struct DinoGame {
  uint16_t ground;     // bit c set: a cactus cell in column c (row 1)
  uint16_t tall;       // bit c set: that cell is the tall variant (looks only)
  uint16_t score, hi;
  uint16_t rng;
  uint8_t  air;        // 0 on the ground, otherwise ticks of flight left
  uint8_t  gap;        // empty columns still needed before the next obstacle group
  uint8_t  grp_left;   // cells of the current obstacle group still to enter
  uint8_t  grp_tall;
  uint8_t  frame;      // running-animation phase
  uint8_t  state;      // DS_*
};

void    dino_init(DinoGame* g, uint16_t seed, uint16_t hi);     // title screen state, high score kept
void    dino_start(DinoGame* g);                                // new run (keeps hi and the random sequence)
uint8_t dino_jump(DinoGame* g);                                 // jump request: DE_JUMP if it started one
uint8_t dino_tick(DinoGame* g);                                 // one step of the world: DE_HIT when the run ends
uint16_t dino_period_ms(const DinoGame* g);                     // time between ticks: 150 ms, down to 70 ms as the score grows
// Fills frame[2][16] with characters: ASCII, or custom character codes 0..G_COUNT-1. Does not touch the LCD.
void    dino_render(const DinoGame* g, char frame[2][DINO_COLS]);
