# Architecture

AdiOS is an OS-inspired runtime for the ATmega328P (Arduino Uno: 2 KB SRAM, 32 KB flash, 1 KB EEPROM, 16 MHz). It has no MMU, no privilege levels and no preemption. It implements the mechanisms an operating-systems course describes (scheduling, allocation, paging, interpretation, an instruction set) inside those limits and measures their cost.

The laptop is a keyboard, a display and a byte store. Every decision (what is cached, which task runs, what an instruction does) is made by the firmware.

```
firmware/adios/adios.ino -> kernel_poll() loop
   |-- shell      line editor, tokenizer, command table (PROGMEM)
   |-- drivers    indicators (LEDs, buzzer sequencer), display (LCD terminal, graphics)
   |-- kernel     pool, sched, syscall, tasks, music, vm, link, xmem, xalloc, lang, cpu, arcade, anim
   |-- hal        UART, GPIO, time, polled-TWI LCD driver, EEPROM and memory accounting
   `-- utils      tokenize, wrap, fmt, timeutil, pgm_compat (pure C/C++)
```

Layering: shell and drivers never touch peripherals; they call `hal_*`. `pool`, `sched`, `vm`, `link`, `xalloc`, `lang`, `cpu`, `music_core`, `tokenize` and `wrap` have no Arduino dependency, so `g++` on the PC compiles and tests the same source that is flashed.

## Main loop and timing
`kernel_poll()` runs each service once with bounded work: watchdog kick, time, indicators, scheduler (one task callback), display, link keep-alive, shell (at most 16 input bytes). There is no `delay()` in normal operation. Time comparisons use unsigned subtraction, so `millis()` rollover is safe. The 4 s hardware watchdog is the backstop for code that never returns. There is no heap and no `String`; buffers are static and text lives in flash.

## Memory pool
One static pool of 8 blocks of 32 B (256 B) is the physical-memory allocator for task state and the page cache. Callers hold handles (`generation << 3 | block`), never addresses. Every access checks owner and size, allocation is first-fit over contiguous blocks, and `pool_check()` verifies the structure before each allocate or free. A violation raises a kernel fault (red LED steady, `status` shows it, cleared by reboot). The pool does not manage all 2 KB: static data, stack and I/O buffers are outside it.

## Scheduler, syscalls, tasks
- **Scheduler** (`sched.cpp`): 4 task control blocks, states READY / RUNNING / WAITING / PAUSED / TERMINATED. Each call runs one ready callback, round robin. Callbacks do bounded work and return; they may sleep with absolute, rollover-safe deadlines. All callbacks share one stack. A callback longer than 20 ms is terminated and counted (detection after the fact). Tasks that wait on the laptop link (the CPU task) are marked slow and get a 3.5 s limit instead.
- **Syscalls** (`syscall.cpp`): `NOP YIELD SLEEP EXIT ALLOC FREE LED TONE NOTIFY` with explicit error codes and owner checks. This is a calling convention, not a privilege boundary.
- **Tasks** (`tasks.cpp`): COUNT, TIMER, LED, SONG, PROG (AdiScript), CPU (AdiCPU-8), GAME and ANIM. Task memory is pool memory owned by the pid and freed however the task ends. Background notifications go to the serial console only and redraw the prompt and the half-typed line.
- **Buzzer ownership** (`indicators.cpp`): one holder at a time; a request while a song plays is refused.

## LCD terminal
`hal_lcd.cpp` drives the HD44780 through the PCF8574 with the AVR TWI unit directly (polled, bounded waits, 100 kHz as rated). A full redraw takes 12.8 ms and one cell 0.85 ms, so the renderer diffs a shadow buffer and writes only changed cells.

Entry mode edits the shell's own line buffer. Viewer mode pages through output like `less`. Long listings are line generators: the viewer asks for LCD line N and the generator is re-run, so nothing is stored and nothing is cut. Generators depend only on the line index and a snapshot taken when the command ran. Short output uses an 8-line ring; overflow is marked `...(cut)`. The graphics API (custom characters, changed-cell flush, display ownership) is described in [GRAPHICS.md](GRAPHICS.md).

## External memory, language, CPU
- The page cache (`vm.cpp`) uses pool blocks as frames, with FIFO or LRU replacement and write-back, over a framed serial link to the laptop ([MEMORY.md](MEMORY.md), [PROTOCOL.md](PROTOCOL.md)).
- AdiScript (`lang.cpp`) is an interpreter that stores its program in EEPROM ([LANGUAGE.md](LANGUAGE.md)).
- AdiCPU-8 (`cpu.cpp`) executes a 64 KB address space whose bytes live behind the page cache ([CPU.md](CPU.md)).

## Firmware profiles
Flash is the binding constraint, so features are compile-time profiles of one source tree. `tools/build.py` selects them. Measured sizes are in the README and [TESTING.md](TESTING.md).

| Profile | Flags | Contents | Leaves out |
|---|---|---|---|
| production | (default) | shell, LCD terminal, pool, scheduler, tasks, buzzer, music | link, AdiScript, CPU |
| core | `--no-music` | production without the music engine | |
| mem | `--vm --no-music` | core + link, page cache, `x*` commands, `membench` | buzzer driver, pool commands |
| lang | `--lang --no-music` | core + AdiScript | buzzer driver |
| cpu | `--cpu` | link, page cache, AdiCPU-8 and `cpu` trainer | music, buzzer, `x*` commands, pool commands |
| cpu+gfx | `--cpu --gfx` | cpu + LCD ports and key input for CPU applications, 6 cache frames | music, buzzer, `x*` commands, `vmstat` |
| arcade | `--arcade` | production + LCD graphics, Dino Run, animations | pool commands |
| debug | `--debug` | production + LCD dump and test probes (needed by the LCD checks in `tools/test.py`) | |

Combinations that do not fit in 32,256 B (language + external memory, music + external memory, CPU + `x*` commands) are not built.

## Limits by design
No memory protection, no preemption (a task that never returns is caught only by the 20 ms rule and the watchdog), no heap, and "virtual" memory means software-managed pages in laptop RAM, not an extension of the AVR address space.
