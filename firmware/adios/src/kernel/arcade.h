// Arcade glue (phase 10): runs a game as a scheduler task on top of the LCD graphics API (gfx_*), routes the keyboard to it
// while it runs, keeps the high score in EEPROM, and gives the LCD and the keyboard back to the shell when it ends.
#pragma once
#include <stdint.h>
#include "../config/config.h"
#include "game_dino.h"

#if ADIOS_ARCADE
#include "sched.h"
enum { GAME_DINO = 0 };
extern const uint8_t arcade_glyphs[][8];   // PROGMEM: the Dino sprites (also used by the runner animation)
bool     arcade_active(void);                 // a game owns the keyboard and the LCD
void     arcade_key(uint8_t c);               // shell -> game: one key byte (Esc / Ctrl+C end the game)
void     arcade_run(Tcb* t, uint32_t now);    // TaskOps for TT_GAME
int8_t   arcade_start(Tcb* t, uint16_t game, uint16_t flags, uint32_t now);   // flags bit 0: no sound effects
void     arcade_stop(Tcb* t);
uint32_t arcade_info(const Tcb* t);           // current score (ps)
#else
static inline bool arcade_active(void) { return false; }
static inline void arcade_key(uint8_t) {}
#endif
