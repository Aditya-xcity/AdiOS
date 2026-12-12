// Music: a scheduler task that plays a melody on the buzzer without blocking anything.
// The task reads one note at a time from PROGMEM, claims the buzzer for the whole song through the
// syscall layer, and schedules note on / gap / next note as absolute deadlines (no drift, no
// delay() loops). Pausing silences the buzzer; killing the task releases it.
// Future host-supplied songs (phase 3) would use the same byte format.
#pragma once
#include <stdint.h>
#include "sched.h"

// Task operations (registered in tasks.cpp).
void     music_run(Tcb* t, uint32_t now);
int8_t   music_start(Tcb* t, uint16_t song_id, uint16_t unused, uint32_t now);
void     music_stop_hook(Tcb* t);
void     music_pause(Tcb* t);
void     music_resume(Tcb* t, uint32_t now);
uint32_t music_info(const Tcb* t);

// Controls used by the shell.
int16_t  music_play(uint8_t song_id, uint32_t now);      // 1-based id; replaces a running song. pid (>0) or SCHED_E_*
bool     music_stop(void);                               // true if a song was running
struct MusicStatus { bool live; uint8_t state, pid, song; uint16_t note, count; };   // song is 1-based; 0 = none yet
void     music_status(MusicStatus* s);
uint8_t  music_last(void);                               // 1-based id of the last song started, 0 if none
