#include "music_core.h"
#include "../utils/pgm_compat.h"

// Equal-temperament frequencies of the octave starting at C4, rounded. Higher octaves double.
static const uint16_t base_hz[12] PROGMEM = { 262, 277, 294, 311, 330, 349, 370, 392, 415, 440, 466, 494 };
static const uint8_t units_tab[8] PROGMEM = { 1, 2, 3, 4, 6, 8, 12, 16 };

uint16_t music_freq(uint8_t pitch) {
  if (pitch == 0 || pitch > MUSIC_PITCH_MAX) return 0;
  uint8_t n = pitch - 1;
  return (uint16_t)(PGM_W(&base_hz[n % 12]) << (n / 12));
}

uint8_t music_units(uint8_t code) { return PGM_B(&units_tab[code & 7]); }

void music_timing(uint8_t pitch, uint8_t code, uint8_t tempo, uint16_t* sound_ms, uint16_t* gap_ms) {
  uint16_t unit = (uint16_t)((15000UL + tempo / 2) / tempo);      // one sixteenth, rounded
  uint16_t dur = (uint16_t)(music_units(code) * unit);
  uint16_t gap = 0;
  if (pitch != 0) {                                               // short silence so repeated notes stay distinct
    gap = dur / 8;
    if (gap < 10) gap = 10;
    if (gap > 50) gap = 50;
  }
  *gap_ms = gap;
  *sound_ms = (uint16_t)(dur - gap);
}
