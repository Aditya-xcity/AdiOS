#include "../config/config.h"
#include "music.h"
#include "music_core.h"
#include "tasks.h"
#include "syscall.h"
#include "../drivers/indicators.h"
#include "../shell/shell.h"
#include "../utils/pgm_compat.h"

// Task state: u[0..1] note index, u[2] phase (0 = start the note, 1 = gap before the next), u[3] song (0-based).

#if ADIOS_MUSIC   // compiled only when music is enabled (config.h)
static uint8_t last_song;                                  // 1-based; 0 = none

static uint16_t note_idx(const Tcb* t) { return (uint16_t)(t->u[0] | (t->u[1] << 8)); }
static void set_idx(Tcb* t, uint16_t i) { t->u[0] = (uint8_t)i; t->u[1] = (uint8_t)(i >> 8); }

int8_t music_start(Tcb* t, uint16_t id, uint16_t, uint32_t now) {
  if (id < 1 || id > music_song_count()) return SCHED_E_ARG;
  if (!buzzer_enabled()) return SCHED_E_OFF;
  if (sys_tone(0) < 0) return SCHED_E_BUSY;                // claim the buzzer (silently) for this task
  set_idx(t, 0);
  t->u[2] = 0;
  t->u[3] = (uint8_t)(id - 1);
  t->wake = now;                                           // planned start of the first note
  last_song = (uint8_t)id;
  return SCHED_OK;
}

void music_run(Tcb* t, uint32_t now) {
  (void)now;                                               // deadlines come from t->wake, not from the (late) call time
  const SongInfo* s = music_song(t->u[3]);
  uint16_t count = PGM_W(&s->count);
  uint16_t i = note_idx(t);
  if (i >= count) {                                        // finished naturally
    sys_notify(NOTE_SONG_DONE);
    sys_exit();
    return;
  }
  const uint8_t* notes = PGM_PTR(const uint8_t*, &s->notes);
  uint8_t note = PGM_B(&notes[i]);
  uint8_t pitch = note >> 3;
  uint16_t sound_ms, gap_ms;
  music_timing(pitch, note & 7, PGM_B(&s->tempo), &sound_ms, &gap_ms);

  // Deadlines are absolute: each step is scheduled from the planned time of the previous one, so
  // scheduling jitter (an LCD update can delay a callback by ~13 ms) never accumulates into tempo drift.
  if (t->u[2] == 0) {
    if (sys_tone(music_freq(pitch)) < 0) { sys_exit(); return; }   // buzzer lost (sound turned off): end quietly
    t->wake += sound_ms;
    if (gap_ms) t->u[2] = 1; else set_idx(t, i + 1);
  } else {
    sys_tone(0);                                           // the gap between notes
    t->wake += gap_ms;
    set_idx(t, i + 1);
    t->u[2] = 0;
  }
  t->state = TS_WAITING;
}

void music_stop_hook(Tcb* t) { buzzer_release(t->pid); }

void music_pause(Tcb* t) { buzzer_note(t->pid, 0); }       // silence now, keep the claim

void music_resume(Tcb* t, uint32_t now) {
  t->wake = now;                                           // timeline restarts; the current note plays again from its start
  t->u[2] = 0;
}

uint32_t music_info(const Tcb* t) { return note_idx(t); }

bool music_stop(void) {
  Tcb* t = sched_find_type(TT_SONG);
  if (!t) return false;
  sched_kill(t->pid);
  return true;
}

int16_t music_play(uint8_t id, uint32_t now) {
  music_stop();                                            // one buzzer: a new song replaces the old one
  uint8_t pid;
  int8_t r = sched_create(TT_SONG, id, 0, now, &pid);
  return r == SCHED_OK ? (int16_t)pid : (int16_t)r;
}

void music_status(MusicStatus* st) {
  Tcb* t = sched_find_type(TT_SONG);
  st->live = t != 0;
  st->song = t ? (uint8_t)(t->u[3] + 1) : last_song;
  st->pid = t ? t->pid : 0;
  st->state = t ? t->state : 0;
  st->note = t ? note_idx(t) : 0;
  const SongInfo* s = music_song(st->song ? st->song - 1 : 0);
  st->count = s ? PGM_W(&s->count) : 0;
}

uint8_t music_last(void) { return last_song; }

#endif  // ADIOS_MUSIC
