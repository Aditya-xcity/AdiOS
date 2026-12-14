// PROGMEM access that also compiles on the host (for unit tests of the pure kernel code).
#pragma once
#if defined(__AVR__)
#include <avr/pgmspace.h>
#define PGM_B(p)       pgm_read_byte(p)
#define PGM_W(p)       pgm_read_word(p)
#define PGM_PTR(T, p)  ((T)pgm_read_word(p))
#else
#define PROGMEM
#define PGM_B(p)       (*(p))
#define PGM_W(p)       (*(p))
#define PGM_PTR(T, p)  (*(p))
#endif
