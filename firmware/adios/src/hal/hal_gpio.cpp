#include "hal.h"

static const uint8_t led_pins[HAL_LED_COUNT] = { PIN_LED_RED, PIN_LED_GREEN };

void hal_serial_init(void) { Serial.begin(SERIAL_BAUD); }

void hal_gpio_init(void) {
  // Only verified pins. D8 and everything else stay in reset-default (input).
  for (uint8_t i = 0; i < HAL_LED_COUNT; i++) {
    digitalWrite(led_pins[i], LOW);
    pinMode(led_pins[i], OUTPUT);
  }
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_BUZZER, OUTPUT);
}

void hal_led_write(uint8_t led, bool on) {
  if (led >= HAL_LED_COUNT) return;
  digitalWrite(led_pins[led], on ? HIGH : LOW);
}

void hal_buzzer_tone(uint16_t hz) { tone(PIN_BUZZER, hz); }

void hal_buzzer_dc(bool on) { digitalWrite(PIN_BUZZER, on ? HIGH : LOW); }

void hal_buzzer_silence(void) {
  noTone(PIN_BUZZER);               // also drives the pin LOW
  digitalWrite(PIN_BUZZER, LOW);
}
