// The built-in task types. Each runs as a bounded callback under the cooperative scheduler.
#pragma once
#include <stdint.h>
#include "../config/config.h"

enum {
  TT_COUNT = 0,      // increments a counter held in task-owned pool memory
  TT_TIMER,          // counts down N seconds, then notifies and ends
  TT_LED,            // toggles an LED at a period until killed, then restores it
#if ADIOS_MUSIC
  TT_SONG,           // plays a melody on the buzzer (see music.h)
#endif
#if ADIOS_LANG
  TT_PROG,           // runs the stored AdiScript program (see lang.h)
#endif
#if ADIOS_ARCADE
  TT_GAME,           // a game on the LCD (see arcade.h)
  TT_ANIM,           // an LCD animation (see anim.h)
#endif
#if ADIOS_CPU
  TT_CPU,            // runs the virtual CPU (see cpu.h)
#endif
  TT_NTYPES
};

void tasks_init(void);

#if ADIOS_GFX
bool app_keys_active(void);                  // a game or CPU program owns the keyboard (and the LCD)
void app_key(uint8_t k);                     // deliver one key to it
#endif                       // registers the task types with the scheduler

#if ADIOS_LANG
#include "lang.h"
const LangStore* prog_store(void);           // the program lives in EEPROM
#endif
