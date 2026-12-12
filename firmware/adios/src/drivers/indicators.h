// Non-blocking LED patterns and buzzer sequencer. Driven by indicators_poll().
#pragma once
#include <stdint.h>
#include "../config/config.h"

enum LedMode : uint8_t { LED_OFF = 0, LED_ON, LED_BLINK, LED_HEARTBEAT };

void    indicators_init(void);
void    indicators_poll(void);

void    led_set(uint8_t led, LedMode mode, uint16_t period_ms);
LedMode led_mode(uint8_t led);
uint16_t led_period(uint8_t led);
void    led_pulse(uint8_t led, uint16_t ms);   // temporary override, then resumes

enum BuzzPattern : uint8_t { BZ_BEEP = 0, BZ_BOOT, BZ_ERROR, BZ_DIAG };

// Buzzer ownership: exactly one user at a time. Beep patterns hold it only while they play; a music
// task claims it for the whole song. A request while someone else holds it is refused (false).
#define BZ_OWNER_NONE    0xFF
#define BZ_OWNER_PATTERN 0xFE
bool    buzzer_play(BuzzPattern p);                // false: sound off or buzzer busy
bool    buzzer_note(uint8_t who, uint16_t hz);     // claims for `who`; hz 0 = silence but keep the claim
void    buzzer_release(uint8_t who);               // silence and free, only if `who` holds it
uint8_t buzzer_owner(void);
#if ADIOS_DEBUG
void    buzzer_test_mute(bool on);                 // run everything normally but drive no pin
#endif
void buzzer_set_enabled(bool on);
bool buzzer_enabled(void);
void buzzer_set_tone_mode(bool tone_mode);   // true: square wave (passive); false: DC (active)
bool buzzer_tone_mode(void);
