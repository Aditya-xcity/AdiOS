# LCD graphics, games and CPU applications

Everything here runs on the Arduino. The laptop supplies keystrokes and, for CPU applications only, the bytes of a program.

## Two ways to run a program
| | Native (`--arcade` profile) | CPU application (`--cpu --gfx` profile) |
|---|---|---|
| What | `game dino`, `anim list / play / stop` | Snake, Pong and number guessing as AdiCPU-8 programs |
| New game without reflashing | no (flash is full) | yes: load another program image |
| Speed | 20 ms frame granularity, no page misses | every instruction fetch goes through the page cache |
| Sound | optional effects (`mute` argument, `sound off`) | none: the buzzer driver is left out for flash |

## LCD graphics API (`drivers/display.cpp`, `hal/hal_lcd.cpp`)
- A 16x2 cell buffer shared with the terminal renderer (no extra SRAM). Only changed cells are sent: `gfx_flush`, or one row at a time with `gfx_flush_row`, because a full repaint takes about 13 ms and a task callback may not exceed 20 ms.
- Eight HD44780 custom characters (CGRAM slots 0..7): `hal_lcd_glyph` uploads a whole 5x8 glyph in one I2C transaction (about 3.3 ms), `hal_lcd_glyph_row` one pixel row at a time.
- Ownership: `gfx_begin()` gives the LCD to one application (refused if another owns it), the terminal renderer stays silent and the cursor is hidden; `gfx_end()` repaints the terminal. Typing in the shell does not take the LCD from a running animation.
- The I2C clock stays at the rated 100 kHz; the driver never clears the LCD, it diffs the cell buffer.

## Dino Run (`game dino [mute]`)
Logic in `kernel/game_dino.cpp` (pure C++, host-tested with a bot that must survive 4,000 ticks on 60 seeds, so the course is fair), task and keyboard glue in `kernel/arcade.cpp`. The dinosaur stands in column 2 and jumps for 5 ticks. Cacti are 1 to 3 cells wide, 7 to 12 empty columns apart at random; the tick shortens from 150 ms to 70 ms as the score rises. Space or Up jump, Enter restarts (ignored for 0.6 s after a crash), Esc or Ctrl+C quits. The high score lives in the last 4 bytes of EEPROM (`[magic][lo][hi][check]`, written only when it improves). State is about 20 bytes of task-owned pool memory.

## Animations (`anim list | play NAME | stop`)
runner, ball, loading, spinner, walker, heart, wave, logo. A frame takes two scheduler turns (row 0, then row 1) to stay under the 20 ms callback limit. The keyboard stays with the shell. One animation at a time.

## CPU applications
A game is a program for AdiCPU-8 whose bytes live in laptop-backed memory ([CPU.md](CPU.md)). The firmware still fetches, decodes and executes every instruction, owns the LCD and reads the keys.

### Ports
`OUT port` takes the value in `A`; `IN port` returns it in `A`. Ports 0 to 4 and `IN 0/1` are in [CPU.md](CPU.md).

| Port | Dir | Meaning |
|---|---|---|
| 5 | OUT | LCD cursor = A (0..31, row x 16 + column); larger values are ignored |
| 6 | OUT | put character A at the cursor and advance (wraps 31 to 0); 0..7 are the custom characters |
| 7 | OUT | flush: send the cells changed since the last flush |
| 8 | OUT | glyph stream: `A = 0x80 + slot` starts a definition of custom character `slot` (0..7); the next eight bytes are its pixel rows and upload when the eighth arrives |
| 9 | OUT | tone: 0 silence, 1..30 note (1 = C4); ignored when sound is off or the buzzer driver is not built in |
| 10 | OUT | clear the cell buffer and home the cursor (nothing is sent until a flush) |
| 2 | IN | next key, 0 if none: `0x10` Up, `0x0E` Down, `0x02` Left, `0x06` Right, `0x0D` Enter, `0x20` Space, other printable keys as ASCII |

The first use of ports 5 to 10 gives the LCD and the keyboard to the program. **Esc or Ctrl+C always ends it** and returns the shell. Sleep with `OUT 4` (A x 10 ms) to set the frame rate. One CPU program runs at a time. The CPU task has a 3.5 s overrun limit instead of 20 ms, because a page miss that meets a slow PC must not be mistaken for a runaway callback. When the program ends, modified cache pages are written back and clean ones dropped from the main loop (not from the key handler, which can be deep in the stack), so the next program never meets stale pages.

### Programs (`programs/cpu/`)
| File | Program | Notes |
|---|---|---|
| `guess.s` | number guessing | Up/Down +-1, Left/Right +-10, Enter submits; TOO HIGH / TOO LOW / YES! with the number of tries |
| `snake.s` | Snake on a 16x4 logical grid | arrow keys; speeds up as you eat; Enter restarts |
| `pong.s` | Pong against the Arduino | Up/Down; first to 5 |
| `porttest.s`, `fib.s`, `alu.s`, `mul.s`, `hello.s` | port and CPU tests | used by the test suites |

The 16x4 grid splits each LCD cell into a top and a bottom sub-cell holding empty / object 1 / object 2, giving 8 non-blank combinations, exactly the eight custom characters.

### Running one
```
python tools/upload.py --cpu --gfx          # flash the profile
python tools/apps.py run snake              # assembles the program and starts the bridge with it loaded
# on the board:
link up
run cpu                                     # arrows/Space play, Esc quits
```
`python tools/apps.py list` shows the programs. Native games: `python tools/upload.py --arcade`, then `game dino`.

## Performance
Measured on the board with the `--appstats` build (`tools/appbench.py`, 20 s runs, scripted keys at human pace). "Frame" is one flush.

| Program | frames/s | instr/s | cache hit | page misses/s | key to LCD flush (avg / max) |
|---|---|---|---|---|---|
| snake | 3.4 | 1,050 | 97.4% | 65 | 160 / 338 ms |
| pong | 4.6 | 513 | 95.5% | 57 | 107 / 288 ms |
| guess (idle polling) | 2.2 | 630 | 98.4% | 23 | 75 / 99 ms |

A program's per-frame code spans more pages than the cache has frames, so misses, not instructions, set the speed. `tests/host/vmsim.cpp` runs the real `vm.cpp` and `cpu.cpp` and reports misses per frame, which is how the games were reshaped (hot path first, once-only code after it, variables next to the entry code). Misses per frame in the simulator: Pong 116 to 12, Snake 40 to 20; the CPU graphics build also uses 6 cache frames instead of 4.

## Verification
Host: Dino 305 checks, 20 application tests (assembler, the real C++ CPU and reference ports), scripted keys in virtual time. Board: arcade and application-port suites ([TESTING.md](TESTING.md)). These see serial text and the firmware's own cell buffer, never the glass. **How the games look and feel on the real LCD, and whether the sound effects are audible, has not been checked by a person.**

## Reference projects
Studied for ideas only (nothing copied): AjayaPhysics Dino, UnsignedArduino Chrome-Dino, SadaleNet Arduino1602Snake, harman-electronics LCD dino, Cicuitology LCD-Special-Characters, hibit-dev/buzzer. Only hibit-dev/buzzer carries an explicit licence (MIT, covering code, not melodies); the others show none. Ideas reimplemented from scratch: load custom characters once, update only changed cells, tick by `millis()` deadlines, edge-triggered jump, and the two-sub-cells-per-cell packing. See also [MUSIC_SOURCES.md](MUSIC_SOURCES.md).
