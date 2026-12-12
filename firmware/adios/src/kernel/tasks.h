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
  TT_NTYPES
};

void tasks_init(void);                       // registers the task types with the scheduler
