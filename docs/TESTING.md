# Testing

## Layers
| Layer | What | How to run |
|---|---|---|
| Host unit tests | C++ tests of the pure kernel code compiled with `g++` (same sources as the firmware): pool, scheduler, page cache, link codec and client, external allocator, AdiScript, AdiCPU-8, music, utils, Dino | `python tools/test.py host` |
| Mutation suite | injects known bugs into the kernel sources; every mutant must be killed by a test | part of `test.py host` (`tests/host/mutation.py`) |
| Python host tests | storage bridge and `HostLink` framing, assembler against the C++ CPU, CPU applications against reference ports, song packer, terminal key translation | part of `test.py host` |
| Device suites | serial tests against the real board, one per firmware profile | `python tools/regress.py` |
| Fuzzers | hostile shell input (`fuzzdev.py`), garbage CPU programs (`cpufuzz.py`), random AdiScript programs and corrupt EEPROM stores (host) | part of `regress.py` |
| Soak and stress | 10 minute lossy-link soak (`soak.py`); repeated launches of CPU applications with random quit timing (`appstress.py`) | part of `regress.py` |

`python tools/regress.py [--soak-minutes N] [--skip-host]` builds and flashes each profile in turn, runs its suites, and restores the production image. It writes `build/regress.log`. Requires `arduino-cli`, `g++`, Python with `pyserial` and a board; the port is detected automatically or set with `--port` / `ADIOS_PORT`.

## What the tests can and cannot see
Device suites compare the board's serial output with independent models kept on the PC (a shadow of the bridge's bytes, a separate replacement simulation, CRCs computed in Python). Debug-build suites also read the firmware's own LCD frame buffer and write counters. **They do not see the glass, the LEDs or the buzzer**; that is what the physical checklist below is for. Code that runs only on the board (shell glue, display, HAL, UART, task glue) has no host coverage. Host line coverage (gcov) of the pure modules is 99 to 100% with branch coverage 80 to 95%; the remaining branches are defensive checks for states that cannot be reached without corrupting memory. The mutation score is weak evidence on its own: mutants are hand-picked point changes.

## Results
Firmware: current tree, `arduino:avr` 1.8.8. Device stages ran on the board over several sessions; each stage is stored in `build/regress_state.json` against the hash of the image it ran on (build date neutralised), and a stage is reused only when the image is unchanged. The firmware code in the tested images is byte-identical to the final tree (comment-only edits afterwards were verified by building both and comparing hashes).

| Stage | Result |
|---|---|
| Host C++ checks | cpu 3,569; dino 305; AdiScript fuzz 36,516; AdiScript 967; link 757; music 172; pool 114; scheduler 103; utils 1,271; vm 116; allocator 29,394; all pass |
| Mutation suite | 113 of 113 mutants killed |
| Python host | bridge and `HostLink` framing 27 tests; assembler cross-run, applications, song packer, terminal keys 31 of 31 |
| Production serial suite | 144 of 144 |
| Shell and UART fuzz, production | pass, 300 rounds, stack minimum 707 B |
| Debug serial and LCD frame-buffer suite | 280 of 280 |
| Link suite (mem profile) | 49 of 49 |
| Shell and UART fuzz, mem | pass, 300 rounds, stack minimum 390 B |
| Link soak (mem), 10 minutes, 3% dropped and 2% corrupted replies | pass |
| Shell and UART fuzz, lang | pass, 250 rounds, stack minimum 590 B |
| AdiScript suite | 31 of 31 |
| CPU suite | 26 of 26 (see intermittent failures) |
| CPU garbage-program fuzz | pass, 40 rounds, all end in `BAD OP` |
| Arcade suite (Dino, eight animations, repeated launches) | 59 of 59 |
| Application-port suite | 13 of 13 (see intermittent failures) |
| Application stress, 60 launches, seed 1 | pass |
| Application stress, seeds 3 to 6 (240 launches) | 0 failures, 0 link events |
| Production image restored and answering (`version`, `uptime`, `mem`) | yes |

Flash and SRAM per profile are in the README.

### Known intermittent failures
Two assertions bound the longest task callback (`TASKMAX`): below 12 ms in the CPU suite and below 20 ms in the application-port suite. A CPU task's callback includes waiting for the laptop when a page misses the cache, and the link qualification measured host latency spikes of 100 ms to 1.4 s, so these assertions partly measure Windows and USB latency. The scheduler accepts this by design: CPU tasks have a 3.5 s overrun limit, and `no task was killed for overrunning` is asserted separately and always passed. `TASKMAX` saturates at 65,535 us.

Observed:
- First full run (host busy compiling an unrelated package): CPU suite 25 of 26 and application ports 12 of 13; six repeated CPU runs then failed 4 of 6 on `TASKMAX` and 2 of 6 lost the link (framing errors on the board).
- Quiet host: CPU suite 6 of 6 at 26 of 26; application ports 6 of 7 at 13 of 13, one failure with `TASKMAX` 65,535 us.
- The recorded final run passed both.

The assertions are unchanged. The cause (host latency tail) is supported by the measured link data but was not isolated per callback. Making the check meaningful would need the firmware to report callback time excluding the link wait, or non-blocking page transfers, which are not implemented.

An earlier theory that a console write could interleave into a link frame (the UART wait loop runs the scheduler) was examined: 40 shell link commands issued while a CPU task faulted 94 times produced no retries, timeouts, CRC errors or wrong data. It was not reproduced and no firmware change was made.

## Defects found by testing (and fixed)
- Characters silently dropped by the LCD viewer, and logical lines broken mid-word: the test compared against the same limit as the code; replaced by independent expectations.
- Scheduler starvation during long console output at 9600 baud (a 100 ms task advanced 2 ticks instead of about 11 during a 1.2 s `help`): the UART wait loop now runs the scheduler (`print_yield`).
- No recovery from a hung task: 4 s hardware watchdog, kicked from every wait path.
- Wave animation callback of 26.8 ms (limit 20 ms): split into two turns.
- Typing in the shell took the LCD from a running animation.
- CPU programs killed by the 20 ms rule when a page miss waited for the PC (callbacks of 65 ms): slow tasks get a 3.5 s limit.
- Stale dirty cache pages of one program corrupted the next: write back and drop at program end.
- Ending a program from the key handler drove the stack minimum to 155 B: the write-back moved to the main loop.
- Host-side link bug (found by `appstress.py`): `HostLink.poll()` abandoned a partial frame on the first empty read instead of after 20 ms of silence. A write-back frame split across two USB reads was destroyed, its payload appeared as console text, the 0x00/0xFF garbage heuristic tripped, and the PC dropped to 9600 while the board stayed at 250000. Seen as garbage bytes after a game ended, a missing end notice and, in one run, 21 of 60 failed launches. Fixed; covered by `HostLinkFramingTest` (fails with the old behaviour). `appstress.py` now also fails on any link event instead of recovering silently.
- Mutation #19 pattern outdated after the scheduler gained a slow-task limit: pattern updated; the mutant is killed.

## Physical verification
Automated tests see serial text and the firmware's own LCD frame buffer. They cannot see the glass, the LEDs or hear the buzzer. Nothing in this section is marked passed unless a person has observed it.

### Observed by the author during early development
| Item | Image | Result |
|---|---|---|
| Terminal: help, up/down and page navigation, stationary display, cursor editing, clear, reboot | first LCD-terminal release | passed |
| Red/green LED control, steady green when ready | same | passed |
| Buzzer: `beep`, `sound dc`, `sound test` pitch steps (440 / 880 / 1320 Hz) | same | passed (clearly distinguishable pitches) |
| Boot, shell, `help`, `mem`, task creation, LED task, `ps`/`jobs`, `song list/play/stop`, timer, LCD status | first task-scheduler release | worked; melody audio not assessed |

These were exercised on earlier firmware. Later images (link, AdiScript, CPU, arcade, applications) have been verified only by the automated suites.

### To do (checklist for the next hardware session)
Record the date, image and result next to each item.

**Audio**
- [ ] `song 1` to `song 5`: recognisable pitch and tempo; `beep` is refused while a song plays.
- [ ] `game dino`: jump and crash effects are audible; `game dino mute` and `sound off` silence them.

**LCD**
- [ ] `membench` with the LCD visible (memory image): no flicker, no frozen rows.
- [ ] A long listing (`help`) while `run count 200` runs: text stays readable.
- [ ] `hang` (debug image): LCD and LEDs recover after the watchdog reset.
- [ ] `lcd status` and viewer after a fresh power cycle.

**Graphics and applications** (arcade and `cpu+gfx` images)
- [ ] `anim play` each of the eight animations: smooth, no ghosting, glyphs readable.
- [ ] `game dino`: cactus and dinosaur shapes read well; controls feel responsive; high score survives a real power cycle.
- [ ] Snake, Pong, guess: 16x4 rendering is legible; key latency acceptable at about 3 to 5 steps per second.
- [ ] `run cpu` with `porttest`: `OUT 2` and `OUT 3` drive the LEDs, `OUT 4` sleeps.
- [ ] Quit each game with Esc and with Ctrl+C: the terminal and prompt return.

**Persistence and link**
- [ ] AdiScript: `LED` and `LCD` statements on the real hardware; a program survives a real power cycle.
- [ ] Power cycle with the bridge running (not only a DTR reset): `link up` recovers.
- [ ] Link at 250000 baud over a different USB port or hub.

