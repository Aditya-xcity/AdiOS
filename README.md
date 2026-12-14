# AdiOS

AdiOS is an OS-inspired embedded runtime and virtual computing environment for the Arduino Uno (ATmega328P: 2 KB SRAM, 32 KB flash, 1 KB EEPROM, 16 MHz). It is not a general-purpose operating system: there is no MMU, no memory protection and no preemption. It implements the mechanisms an operating-systems course describes (scheduling, allocation, paging, interpretation, an instruction set) on a device small enough that each one has a visible cost, and measures that cost on real hardware.

<!-- Add real photographs of the board and a short demonstration video under assets/ and link them here. -->

## Why it exists
Operating-systems concepts are usually met as diagrams or simulators. On a 2 KB microcontroller they are constraints: a cache miss costs milliseconds against microseconds for a hit, a task that never returns freezes the board, and a 1 KB EEPROM is the whole disk. AdiOS builds those mechanisms on the device and reports measured numbers instead of estimates. The design question behind it is how much of a computing environment fits when the laptop is only allowed to be a keyboard, a display and a byte store.

## What it provides
- **Shell and LCD terminal**: a command shell over serial, mirrored on a 16x2 LCD with line editing and a `less`-style viewer.
- **Kernel**: a cooperative scheduler (4 tasks), system calls with owner checks, a fixed-block memory allocator with generation-checked handles, and a hardware watchdog.
- **Hardware abstraction layer**: UART, GPIO, time, a polled-TWI LCD driver, EEPROM and memory accounting.
- **Host-backed virtual memory**: a page cache (FIFO or LRU, write-back) over a CRC-framed serial link to a byte store in the laptop's RAM.
- **AdiCPU-8**: an 8-bit CPU with a 64 KB address space, executed instruction by instruction on the Arduino, with an assembler on the PC.
- **AdiScript**: a line-numbered BASIC-style interpreter whose program lives in EEPROM.
- **Graphics and applications**: LCD custom-character graphics, a native Dino Run game, eight animations, and Snake, Pong and a guessing game written as AdiCPU-8 programs.

## Architecture
```
 laptop (Windows)                                   Arduino Uno
 tools/terminal.py                                  firmware/adios
   keys  --- KEY frames ---------------------->       shell
   text  <-- console text ---------------------       tasks: COUNT TIMER LED SONG PROG CPU GAME ANIM
 tools/hostlink.py + storage_bridge.py                scheduler  syscalls  pool allocator
   byte store <-- READ/WRITE frames <---------        page cache (vm)  link  xalloc
   (laptop RAM, volatile)                             AdiCPU-8  AdiScript
                                                      drivers: display, LEDs, buzzer
                                                      HAL: UART, GPIO, time, TWI LCD, EEPROM
```
Every decision (which page is resident, which task runs, what an instruction does) is made by the firmware. The laptop never decodes, schedules or allocates. Details: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### Kernel and scheduler
Four task control blocks, round robin, one callback per scheduler turn, absolute rollover-safe sleep deadlines. All tasks share one stack. A callback longer than 20 ms is terminated and counted; tasks that wait on the laptop link get a longer limit; the 4 s watchdog catches anything that never returns. Task memory is pool memory owned by the pid and freed however the task ends.

### Memory allocator
One 256-byte pool (8 blocks of 32 B). Callers hold handles, never addresses; each access checks owner and size, and the structure is verified on every allocate and free.

### Host-backed virtual memory
A software-managed address space reached through `vm_read` and `vm_write`. Pages are 32 bytes, held in 4 pool blocks (6 in the application profile), replaced FIFO or LRU, written back when dirty. The backing store is bytes in the laptop's RAM behind a framed link (CRC-16, sequence numbers, retries). It is **not** physical Arduino RAM: it does not extend the stack, heap or pointers, it is volatile, and a miss costs about 80 times a hit. Unwritten pages read as `NO DATA`, never as zeros. See [docs/MEMORY.md](docs/MEMORY.md) and [docs/PROTOCOL.md](docs/PROTOCOL.md).

### AdiCPU-8
Registers `A`, `B`, `C` (`BC` is a 16-bit pointer), 16-bit `PC` and `SP`, flags `Z` `C` `N`. Roughly 70 opcodes: register moves, 8-bit ALU, immediate forms, conditional jumps, `CALL`/`RET`, `PUSH`/`POP`, shifts and `IN`/`OUT` ports for console, LEDs, sleep, LCD and keys. Its 64 KB memory lives behind the page cache, so code and stack are fetched on demand. A trainer view shows the registers on the LCD. See [docs/CPU.md](docs/CPU.md).

### AdiScript
Integer-only BASIC with variables `A` to `Z`, `FOR`/`NEXT`, `GOSUB`, `IF`, `PRINT`, `SLEEP`, `LED` and `LCD`. Programs are stored in EEPROM and run as a scheduler task, so a runaway `GOTO` cannot freeze the shell. See [docs/LANGUAGE.md](docs/LANGUAGE.md).

### Graphics and applications
A cell buffer shared with the terminal, eight custom characters, changed-cell flushes and explicit LCD ownership. Native: `game dino`, `anim`. Applications: AdiCPU-8 programs drawing through ports 5 to 10, loadable without reflashing. See [docs/GRAPHICS.md](docs/GRAPHICS.md).

## Hardware
Arduino Uno, 16x2 HD44780 LCD on a PCF8574 I2C backpack (0x27), red LED on D9, green LED on D10, buzzer on D7. Pin map and driver notes: [docs/HARDWARE.md](docs/HARDWARE.md). The host tools were developed and tested on Windows; `tools/terminal.py` uses `msvcrt` and is Windows-only.

## Firmware profiles
Flash is the binding constraint, so features are compile-time profiles of one source tree. Combinations that do not fit are not built.

| Profile | Build flags | Contents |
|---|---|---|
| production | (none) | shell, LCD terminal, scheduler, tasks, allocator, buzzer, music |
| core | `--no-music` | production without the music engine |
| mem | `--vm --no-music` | core + link, page cache, `x*` commands, `membench` |
| lang | `--lang --no-music` | core + AdiScript |
| cpu | `--cpu` | link, page cache, AdiCPU-8 and trainer |
| cpu+gfx | `--cpu --gfx` | cpu + LCD ports for applications, 6 cache frames |
| arcade | `--arcade` | production + graphics, Dino Run, animations |
| debug | `--debug` | production + LCD dump and test probes |

### Measured flash and SRAM
Compiled with arduino-cli, `arduino:avr` 1.8.8 (avr-gcc 7.3), `-Os -flto -mcall-prologues -mrelax`. Flash limit 32,256 B, SRAM 2,048 B.

| Profile | Flash (B) | Flash used | Free (B) | Static SRAM (B) | SRAM used |
|---|---|---|---|---|---|
| production | 27,548 | 85% | 4,708 | 1,083 | 52% |
| core (`--no-music`) | 24,480 | 75% | 7,776 | 1,081 | 52% |
| mem (`--vm --no-music`) | 31,996 | 99% | 260 | 1,373 | 67% |
| lang (`--lang --no-music`) | 30,776 | 95% | 1,480 | 1,184 | 57% |
| cpu (`--cpu`) | 31,856 | 98% | 400 | 1,419 | 69% |
| cpu+gfx (`--cpu --gfx`) | 32,012 | 99% | 244 | 1,422 | 69% |
| arcade (`--arcade`) | 31,028 | 96% | 1,228 | 1,130 | 55% |
| debug (`--debug`) | 31,788 | 98% | 468 | 1,088 | 53% |

Static SRAM excludes the stack. The memory, cpu and cpu+gfx images have 244 to 400 bytes of flash left, so any new feature there needs something else to go. Minimum stack headroom seen in the fuzzers: 707 B (production), 390 B (mem), 590 B (lang).

## Install and build
Requirements: [arduino-cli](https://arduino.github.io/arduino-cli/) with the `arduino:avr` core, Python 3 with `pyserial`, and `g++` for the host tests.
```
arduino-cli core install arduino:avr@1.8.8
pip install pyserial
python tools/build.py                     # compile the production image and print flash/SRAM
python tools/upload.py                    # compile and flash it
python tools/terminal.py                  # terminal (Ctrl+] exits)
```
The serial port is detected automatically when exactly one USB serial device is present; otherwise pass `--port COM5` or set `ADIOS_PORT`. Other profiles: `python tools/upload.py --vm --no-music`, `--lang --no-music`, `--cpu`, `--cpu --gfx`, `--arcade`. Close the terminal before uploading (it holds the port).

## Example commands
Production image:
```
help          mem          status
run count 500             run led red 300           ps            kill all
song 2                    (needs music; melodies are not yet verified by ear)
```
External memory (`--vm --no-music`; run `python tools/terminal.py`, it acts as the memory bridge):
```
link up                   UP 250000 BAUD 1024KB
xalloc 1000 z             X1 1024B
xwrite 1 0 1 2 3 0xAA     xread 1 0 8
vmstat                    membench
swap policy fifo          swap frames 2          membench
```
AdiScript (`--lang --no-music`):
```
10 for i=1 to 5
20 print i; " squared is "; i*i
30 next i
run prog
```
AdiCPU-8 (`--cpu`):
```
python tools/asm.py programs/cpu/fib.s
python tools/terminal.py --ram64k --image programs/cpu/fib.bin@0x0100
link up          cpu reset 256          cpu step 40          run cpu
```
Applications (`--cpu --gfx`):
```
python tools/apps.py run snake            # then on the board: link up, run cpu (Esc quits)
```
Arcade (`--arcade`): `game dino`, `anim list`, `anim play runner`. Full command list: [docs/COMMANDS.md](docs/COMMANDS.md).

## Testing
Host tests (C++ unit tests of the pure kernel code, a mutation suite, Python tests) run with `python tools/test.py host`. The device regression `python tools/regress.py` flashes each profile in turn, runs its serial suite, fuzzers, soak and stress tests, and restores the production image. Strategy, coverage limits and results: [docs/TESTING.md](docs/TESTING.md).

Latest results (details in [docs/TESTING.md](docs/TESTING.md)):

| Suite | Result |
|---|---|
| Host C++ unit tests (pool, scheduler, page cache, link, allocator, AdiScript, AdiCPU-8, music, Dino, utils) | all pass (about 73,000 checks) |
| Mutation suite over the kernel sources | 113 of 113 mutants killed |
| Python host tests (bridge and link framing, assembler against the C++ CPU, applications, terminal keys) | all pass |
| Device: production serial / debug serial and LCD buffer | 144 of 144 / 280 of 280 |
| Device: link (mem) / AdiScript / CPU / arcade / application ports | 49 of 49 / 31 of 31 / 26 of 26 / 59 of 59 / 13 of 13 |
| Fuzzers: shell and UART (production, mem, lang), garbage CPU programs | pass (300, 300, 250 and 40 rounds) |
| Link soak, 10 minutes, 3% replies dropped and 2% corrupted | pass |
| Application stress, repeated launches with random quit timing | 60 of 60 launches clean; seeds 3 to 6 (240 launches) 0 failures, 0 link events |

Two timing assertions (longest task callback below 20 ms in the CPU and application-port suites) fail intermittently because a CPU task's callback includes waiting for the laptop; see [docs/TESTING.md](docs/TESTING.md#known-intermittent-failures).

## Limitations
- Cooperative scheduling with no memory protection: a task that never returns is detected only after the fact (20 ms) and by the watchdog.
- Host-backed memory is volatile, depends on the laptop being present, and a miss stalls the scheduler for up to 3 s in the worst case.
- Flash does not hold every feature at once; see the profile table.
- Scheduling latency depends on the host: a CPU task's callback includes waiting for the laptop, so the longest callback varies with USB and Windows load. Two test assertions bounding it (20 ms) are kept unchanged and fail intermittently ([docs/TESTING.md](docs/TESTING.md#known-intermittent-failures)).
- The terminal and bridge (`tools/terminal.py`) are Windows-only.
- Automated tests cannot see the LCD glass, the LEDs or the buzzer. Only the items in the physical checklist marked observed have been seen by a person; the graphics, games, animations and music melodies have not ([docs/TESTING.md](docs/TESTING.md#physical-verification)).
- The device signature read is unreliable on the test board, so chip identity is not independently verified.

## Acknowledgments
AdiOS was developed as an independent embedded systems project by Aditya Bhardwaj, with AI-assisted implementation, debugging and testing.

## Third-party components
- Firmware images link the Arduino AVR core and `EEPROM` library (LGPL-2.1) and avr-libc; they are installed with the toolchain and not included in this repository. Anyone distributing compiled firmware must comply with their licences.
- `pyserial` (BSD-3-Clause) is installed with pip. `firmware/diagnostics` (an early bring-up sketch) needs the separately installed `LiquidCrystal_I2C` library.
- The built-in melodies are public-domain compositions (traditional, Beethoven, Pierpont) in our own simplified transcriptions, plus one original jingle; see [docs/MUSIC_SOURCES.md](docs/MUSIC_SOURCES.md). Reference projects for the games were read for ideas only and nothing was copied ([docs/GRAPHICS.md](docs/GRAPHICS.md)).

## License
MIT, see [LICENSE](LICENSE). It covers the code and original material in this repository, not the third-party components above.
