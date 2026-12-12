// Built-in melodies. Every tune below is either in the public domain or written for this project;
// the note data are our own transcriptions (see docs/MUSIC_SOURCES.md for sources and caveats).
// Nothing from the GitHub song collections is used.
#include "music_core.h"
#include "../config/config.h"
#include "../utils/pgm_compat.h"


#if ADIOS_MUSIC   // compiled only when music is enabled (config.h)
enum : uint8_t {
  R = 0,
  C4 = 1, CS4, D4, DS4, E4, F4, FS4, G4, GS4, A4, AS4, B4,
  C5, CS5, D5, DS5, E5, F5, FS5, G5, GS5, A5, AS5, B5, C6
};
enum : uint8_t { U1 = 0, U2, U3, U4, U6, U8, U12, U16 };           // sixteenth units 1,2,3,4,6,8,12,16
#define N(p, u) ((uint8_t)(((p) << 3) | (u)))

// Twinkle Twinkle Little Star: traditional (melody of "Ah! vous dirai-je, Maman", 18th century).
// 4/4, quarter = U4, half = U8. Six phrases of two bars.
static const uint8_t twinkle[] PROGMEM = {
  N(C4,U4),N(C4,U4),N(G4,U4),N(G4,U4),N(A4,U4),N(A4,U4),N(G4,U8),
  N(F4,U4),N(F4,U4),N(E4,U4),N(E4,U4),N(D4,U4),N(D4,U4),N(C4,U8),
  N(G4,U4),N(G4,U4),N(F4,U4),N(F4,U4),N(E4,U4),N(E4,U4),N(D4,U8),
  N(G4,U4),N(G4,U4),N(F4,U4),N(F4,U4),N(E4,U4),N(E4,U4),N(D4,U8),
  N(C4,U4),N(C4,U4),N(G4,U4),N(G4,U4),N(A4,U4),N(A4,U4),N(G4,U8),
  N(F4,U4),N(F4,U4),N(E4,U4),N(E4,U4),N(D4,U4),N(D4,U4),N(C4,U8),
};

// Ode to Joy: Ludwig van Beethoven, 9th Symphony, 4th movement (1824). Main theme, twice
// (second ending). 4/4: dotted quarter = U6, eighth = U2.
static const uint8_t ode[] PROGMEM = {
  N(E4,U4),N(E4,U4),N(F4,U4),N(G4,U4), N(G4,U4),N(F4,U4),N(E4,U4),N(D4,U4),
  N(C4,U4),N(C4,U4),N(D4,U4),N(E4,U4), N(E4,U6),N(D4,U2),N(D4,U8),
  N(E4,U4),N(E4,U4),N(F4,U4),N(G4,U4), N(G4,U4),N(F4,U4),N(E4,U4),N(D4,U4),
  N(C4,U4),N(C4,U4),N(D4,U4),N(E4,U4), N(D4,U6),N(C4,U2),N(C4,U8),
};

// Fur Elise (Bagatelle in A minor, WoO 59): Ludwig van Beethoven, composed about 1810. Opening
// theme, right hand. 3/8 with sixteenth-note runs: a two-unit pickup, then bars of six units.
static const uint8_t elise[] PROGMEM = {
  N(E5,U1),N(DS5,U1),
  N(E5,U1),N(DS5,U1),N(E5,U1),N(B4,U1),N(D5,U1),N(C5,U1),   N(A4,U2),N(R,U1),N(C4,U1),N(E4,U1),N(A4,U1),
  N(B4,U2),N(R,U1),N(E4,U1),N(GS4,U1),N(B4,U1),             N(C5,U2),N(R,U1),N(E4,U1),N(E5,U1),N(DS5,U1),
  N(E5,U1),N(DS5,U1),N(E5,U1),N(B4,U1),N(D5,U1),N(C5,U1),   N(A4,U2),N(R,U1),N(C4,U1),N(E4,U1),N(A4,U1),
  N(B4,U2),N(R,U1),N(E4,U1),N(C5,U1),N(B4,U1),              N(A4,U6),
};

// Jingle Bells: James Lord Pierpont, 1857 (public domain). Refrain. 4/4.
static const uint8_t jingle[] PROGMEM = {
  N(E4,U4),N(E4,U4),N(E4,U8),  N(E4,U4),N(E4,U4),N(E4,U8),
  N(E4,U4),N(G4,U4),N(C4,U6),N(D4,U2),  N(E4,U16),
  N(F4,U4),N(F4,U4),N(F4,U6),N(F4,U2),  N(F4,U4),N(E4,U4),N(E4,U4),N(E4,U2),N(E4,U2),
  N(G4,U4),N(G4,U4),N(F4,U4),N(D4,U4),  N(C4,U16),
};

// AdiOS jingle: original, written for this project (released with the project's code). 4/4.
static const uint8_t adios[] PROGMEM = {
  N(C4,U2),N(E4,U2),N(G4,U2),N(C5,U2),  N(G4,U2),N(E4,U2),N(C4,U4),
  N(D4,U2),N(F4,U2),N(A4,U2),N(D5,U2),  N(A4,U2),N(F4,U2),N(D4,U4),
  N(C4,U2),N(G4,U2),N(C5,U12),
};

#if ADIOS_DEBUG
// Test tune (debug builds only): three notes of exactly 400 ms (4 units at tempo 150 = 100 ms/unit).
static const uint8_t testsong[] PROGMEM = { N(A4,U4), N(E5,U4), N(A4,U4) };
#endif

#define NOTES(a) a, (uint16_t)sizeof(a)
static const char nm_twinkle[] PROGMEM = "Twinkle";
static const char nm_ode[]     PROGMEM = "Ode Joy";
static const char nm_elise[]   PROGMEM = "FurElise";
static const char nm_jingle[]  PROGMEM = "Jingle";
static const char nm_adios[]   PROGMEM = "AdiOS";
#if ADIOS_DEBUG
static const char nm_test[]    PROGMEM = "TEST";
#endif

static const SongInfo songs[] PROGMEM = {
  { nm_twinkle, NOTES(twinkle), 100 },
  { nm_ode,     NOTES(ode),     108 },
  { nm_elise,   NOTES(elise),   120 },
  { nm_jingle,  NOTES(jingle),  130 },
  { nm_adios,   NOTES(adios),   140 },
#if ADIOS_DEBUG
  { nm_test,    NOTES(testsong), 150 },
#endif
};

uint8_t music_song_count(void) { return (uint8_t)(sizeof(songs) / sizeof(songs[0])); }
const SongInfo* music_song(uint8_t idx) { return idx < music_song_count() ? &songs[idx] : 0; }

#endif  // ADIOS_MUSIC
