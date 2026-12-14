# Shell commands

Prompt `adi@uno:/> ` on serial. Commands are lowercase, lines are at most 63 characters, `"double quotes"` group words. Which commands exist depends on the firmware profile ([ARCHITECTURE.md](ARCHITECTURE.md#firmware-profiles)); `help` lists what the running image has, and `help <cmd>` prints one command's usage. Keys and the wire encoding: [PROTOCOL.md](PROTOCOL.md).

## LCD terminal
**Entry mode** (default): row 0 shows the last output line (`+` in column 16 when more exists: press Up), row 1 shows `> command` with the hardware cursor. Left/Right/Home/End move the cursor, typing inserts at the cursor, Backspace deletes, Esc or Ctrl+U erases the line, Ctrl+C cancels, Ctrl+L clears the display.

**Viewer mode** (like `less`, two lines per screen, `^`/`v` in column 16): opens automatically when a command prints two or more lines, and with Up from entry mode. Up/Down scroll one line, PageUp/PageDown two, Home/End jump, Esc/Enter/Ctrl+C return to the prompt. Nothing scrolls by itself and an idle display is never rewritten.

One logical line is one LCD line of at most 15 characters. `help`, `about`, `sysinfo`, `status`, `mem`, `ps`, `jobs`, `blocks` and the memory listings are line generators; on serial the same line is followed by a short technical note.

Quiet defaults: green LED steady when ready, red off, buzzer silent except `beep`, no boot sound (`BOOT_SOUND_DEFAULT` in `config.h`), error alerts off until `alerts on`.

## System
| Command | Description |
|---|---|
| `help [cmd]`, `version`, `about`, `clear` | basics |
| `uptime`, `sysinfo`, `status`, `mem` | system information. `mem` separates total RAM, static data, the managed pool, allocated and free blocks, and stack headroom (now and minimum) |
| `reboot` | watchdog reset (500 ms) |
| `led <red\|green> <on\|off\|blink [50-5000]\|heartbeat\|auto>` | LED control; `auto` = green on, red off |
| `beep`, `sound <on\|off\|tone\|dc\|test>`, `alerts <on\|off>` | buzzer. `sound test` plays 440, 880 and 1320 Hz, then a steady DC level |
| `lcd clear \| status \| print TEXT` | clear the output, show live status, show text |
| `alloc SIZE`, `free ID`, `blocks` | pool allocator: allocate 1-256 B as the kernel, free a handle, one line per block (`B0 K H9 x2`, `B2 free`) plus a structure check. Errors: `BAD HANDLE`, `DOUBLE FREE`, `OWNED BY T2`, `POOL CORRUPT` |

## Tasks
| Command | Description |
|---|---|
| `run count [100..60000 ms]` | counter task |
| `run timer 1..65535` | countdown in seconds, then a notification |
| `run led red\|green [50..5000 ms]` | blink task |
| `run song N`, `song [ID\|list\|play ID\|stop\|pause\|resume\|next\|prev\|status]` | music (production and arcade images) |
| `ps`, `jobs` | task table (`PID NAME ST`) |
| `kill PID`, `kill all`, `pause PID`, `resume PID` | task control; `kill` frees the task's memory, restores LEDs and releases the buzzer |

Range errors name the valid range, for example `run count [100..60000 ms]`.

## External memory (`mem` profile; needs `tools/terminal.py`)
| Command | Description |
|---|---|
| `link [up\|down\|status]` | negotiate 250000 baud with the bridge (fallback: stay at 9600), end the link, or show it |
| `xalloc BYTES [z]` | allocate external memory (page-rounded, first fit, up to 8 allocations); `z` zero-fills. Without `z` pages are unwritten and read as `NO DATA`; a partial write into an unwritten page is refused |
| `xfree H`, `xls` | release / list (`X1 1024B @0`) |
| `xwrite H OFF BYTE..` | write up to 5 bytes (decimal or `0x..`) |
| `xread H OFF LEN` | hex dump of 1..64 bytes |
| `xsum H` | CRC-16 of a whole allocation |
| `vmstat` | hits, faults, hit %, evictions, write-backs, resident/dirty/pinned pages, link transactions, retries, timeouts, CRC errors |
| `swap [sync\|drop\|reset\|policy fifo\|lru\|frames 1..4]` | write back dirty pages, forget clean pages, reset counters, choose the replacement policy, limit the cache frames |
| `membench` | measured cost per operation: write-back, cold miss, hit, random read |

Errors: `OUT OF RANGE`, `BAD HANDLE`, `NO FREE HANDLE`, `NO SPACE`, `NO DATA (unwritten/lost)`, `LINK DOWN (cache only)`, `ALL PAGES PINNED`, `NO MEMORY LINK (link up)`.

## AdiScript (`lang` profile; [LANGUAGE.md](LANGUAGE.md))
| Command | Description |
|---|---|
| `10 PRINT 1` (a line starting with a number) | store or replace that line in the EEPROM program; a bare number deletes it |
| `prog [list]`, `prog new`, `prog stat`, `prog run` | list, erase, line and byte counts, start |
| `run prog` | same as `prog run`; `NO PROGRAM` if empty |

## AdiCPU-8 (`cpu` profiles; [CPU.md](CPU.md))
| Command | Description |
|---|---|
| `run cpu [ADDR]` | run as a scheduler task from ADDR (default 0x0100); ends with `HALTED @pc`, `BAD OP @pc`, `MEM FAULT @pc` or `LINK DOWN` |
| `cpu regs`, `cpu reset [ADDR]` | registers on serial and as a two-row LCD view; reset |
| `cpu step [N]` | run N (1..1000) instructions in the shell, then show registers |
| `cpu mem ADDR [LEN]` | hex dump of virtual memory (1..32 bytes) through the page cache |

## Arcade (`arcade` profile; [GRAPHICS.md](GRAPHICS.md))
| Command | Description |
|---|---|
| `game dino [mute]` | Dino Run on the LCD (Space/Up jump, Enter restart, Esc quit) |
| `anim list \| play NAME \| stop` | LCD animations; the keyboard stays with the shell |

## Diagnostic build only (`python tools/build.py --debug`)
`lcd dump`, `testout N`, `testwrap`, `sys`, `sysbench`, `buzzmute`, `peek`, `poke`, `corrupt`, `hang` (watchdog test), `lcdbench`. They do not exist in release images.
