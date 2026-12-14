# Hardware

## Requirements
- Arduino Uno (ATmega328P, 16 MHz, 32,256 B usable flash, 2 KB SRAM, 1 KB EEPROM), FQBN `arduino:avr:uno`.
- 16x2 HD44780 LCD behind a PCF8574 I2C backpack (address 0x27; 0x3F is tried as a fallback).
- Red LED, green LED, and a buzzer.
- USB cable to a PC that runs the host tools (Windows is what the project was developed and tested on).

## Pin map
| Pin | Component | Notes |
|---|---|---|
| D7 | Buzzer | driven with `tone()` (Timer2), or a steady level (`sound dc`) |
| D9 | Red LED | |
| D10 | Green LED | steady on = system ready |
| A4 / A5 | LCD SDA / SCL | |
| D8 | not used | no observable component; left as an input and never driven |

The pin map is in `firmware/adios/src/config/config.h` and `docs/hardware_map.json`. `firmware/diagnostics/diagnostics.ino` is an early bring-up sketch whose pin names are wrong (D7 `WHITE_LED`, D8 `BUZZER`, D10 `BLUE_LED`); it is kept for reference only.

## Verification status
- **Observed by the author during early development** (see [TESTING.md](TESTING.md#physical-verification)): LCD terminal, both LEDs, shell, task commands, buzzer beep, and `sound test` pitch steps and DC level.
- **Not observed**: music engine melodies (tempo, pitch accuracy), Dino sound effects, the LCD graphics, animations and CPU games, and anything in the checklist in TESTING.md.
- Chip identity: the device signature read returns flash contents on this board rather than the signature row, so `sysinfo` reports it as unreliable (`BAD`). The firmware runs as a standard `arduino:avr:uno` build.

## LCD driver
`hal_lcd.cpp` drives the HD44780 through the PCF8574 with the AVR TWI unit directly, at the rated 100 kHz. A `static_assert` in `config.h` rejects 400 kHz because the gap between characters (22 us) would be below the controller's 37 us execution time.

| Driver | I2C clock | Full 32-cell redraw | Single cell |
|---|---|---|---|
| LiquidCrystal_I2C + Wire (replaced) | 100 kHz | 50.1 ms | 2.95 ms |
| built-in polled TWI | 100 kHz | 12.8 ms | 0.85 ms |

The author exercised this driver during manual sessions on the first task-scheduler image (shell, status, task commands). Flicker and ghosting under memory traffic and graphics are not yet checked; see the physical checklist.

## Timers and interrupts
| Resource | Owner |
|---|---|
| Timer0 | Arduino core: `millis()` |
| Timer2 | `tone()` for the buzzer |
| Timer1 | free |
| UART0 | `hal_uart.cpp`: interrupt-driven 64-byte rings, 8N1, 9600 baud or 250000 baud while linked |
| TWI | polled by the LCD driver |
| Watchdog | 4 s, kicked from the main loop and from the wait loops |

AdiOS installs only the UART RX and UDRE interrupt handlers of its own.
