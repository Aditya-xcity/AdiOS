// Non-blocking LED patterns and buzzer sequencer. Driven by indicators_poll().
#pragma once
#include <stdint.h>

enum LedMode : uint8_t { LED_OFF = 0, LED_ON, LED_BLINK, LED_HEARTBEAT };

void    indicators_init(void);
void    indicators_poll(void);

void    led_set(uint8_t led, LedMode mode, uint16_t period_ms);
LedMode led_mode(uint8_t led);
uint16_t led_period(uint8_t led);
void    led_pulse(uint8_t led, uint16_t ms);   // temporary override, then resumes

enum BuzzPattern : uint8_t { BZ_BEEP = 0, BZ_BOOT, BZ_ERROR, BZ_DIAG };

void buzzer_play(BuzzPattern p);
void buzzer_set_enabled(bool on);
bool buzzer_enabled(void);
void buzzer_set_tone_mode(bool tone_mode);   // true: square wave (passive); false: DC (active)
bool buzzer_tone_mode(void);
