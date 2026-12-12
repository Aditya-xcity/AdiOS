// Melody format and timing: pure C++ (host unit-tested), no hardware.
//
// One byte per note:  bits 7..3 = pitch (0 = rest, 1..30 = semitones above C4, so 1 = C4, 10 = A4,
// 13 = C5, 25 = C6, 30 = F6), bits 2..0 = duration code (units of a sixteenth note: 1,2,3,4,6,8,12,16).
// A song is a PROGMEM array of such bytes plus a tempo (quarter notes per minute). A sixteenth
// note lasts 15000/tempo ms. Songs are never copied to SRAM: notes are read one at a time.
// Future host-supplied songs use the same byte format (the laptop sends raw bytes only).
#pragma once
#include <stdint.h>

#define MUSIC_PITCH_MAX 30

struct SongInfo {             // stored in PROGMEM
  const char*    name;        // PROGMEM, at most 8 characters
  const uint8_t* notes;       // PROGMEM
  uint16_t       count;       // number of notes
  uint8_t        tempo;       // quarter notes per minute (40..250)
};

uint16_t music_freq(uint8_t pitch);                 // Hz; 0 for a rest or an invalid pitch
uint8_t  music_units(uint8_t code);                 // duration code -> sixteenth units
// Splits one note into an audible part and a short silent gap (articulation), in ms.
// For a rest: all silence, reported as sound_ms with freq 0 by the caller.
void     music_timing(uint8_t pitch, uint8_t code, uint8_t tempo, uint16_t* sound_ms, uint16_t* gap_ms);

// Song table (songs.cpp). Index 0 .. music_song_count()-1.
uint8_t         music_song_count(void);
const SongInfo* music_song(uint8_t idx);            // PROGMEM pointer, or null
