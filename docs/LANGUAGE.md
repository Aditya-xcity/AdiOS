# AdiScript

A small line-numbered BASIC-style language, **interpreted on the Arduino**. Profile: `python tools/upload.py --lang --no-music` ([ARCHITECTURE.md](ARCHITECTURE.md#firmware-profiles)).

## Design and non-goals
- Purpose: try a loop or an LED/LCD experiment at the board without a PC toolchain. The alternative is writing C++ and re-flashing; AdiScript trades speed for instant edit-run cycles on the device.
- It is an interpreter of text lines, not a compiler. No tokenizer or bytecode: a tokenizer would have cost about 1.5 KB of flash for a gain in speed that the 5,000 lines/s already measured does not need.
- No `INPUT`, no strings as values, no arrays: each would need heap or parsing state that does not fit in the 2 KB SRAM; they are non-goals.

## Editing
Type a numbered line at the prompt: `10 print "hi"`. The program lives in **EEPROM** (1,024 B), so it survives reset and power loss; it is read one line at a time, never copied to SRAM.

| Input | Effect |
|---|---|
| `10 PRINT 1` | store or replace line 10 (kept sorted; 1..65535; at most 60 characters of text) |
| `10` | delete line 10 |
| `prog` / `prog list` | list the program (the LCD pages through it like any listing) |
| `prog new`, `prog stat` | erase the program / line count and bytes used |
| `prog run` or `run prog` | start it as a scheduler task (`ps` shows `PROG`; `kill PID` stops it) |

Errors: `BAD LINE NUMBER (1..65535)`, `LINE TOO LONG (max 60)`, `PROGRAM FULL` (a refused edit changes nothing). Inserting in the middle moves the rest of the program inside EEPROM: only changed bytes are written (3.3 ms each), so a mid-program insert can block the board for about a second; the EEPROM is rated for about 100,000 writes per cell.

## Language
Values are 16-bit signed integers; arithmetic wraps (`32767+1` is `-32768`); `/` truncates toward zero; `/` and `%` by zero are errors. Variables are the single letters `A`..`Z` (start at 0 on every run).

| Statement | Meaning |
|---|---|
| `LET A=expr` or `A=expr` | assignment |
| `PRINT item;item,item` | items are `"text"` or expressions; `;` joins, `,` inserts a space; always ends the line; output is cut at 40 characters |
| `IF expr THEN n` / `IF expr GOTO n` | jump to line `n` when the expression is not zero (line numbers are literals) |
| `GOTO n`, `GOSUB n`, `RETURN` | calls nest 4 deep |
| `FOR v=a TO b [STEP s]`, `NEXT [v]` | limits evaluated once; an empty range skips the loop; 4 loops deep; `STEP 0` is an error |
| `SLEEP ms` | does not block the board: the task sleeps in the scheduler (`SLEEP 0` yields) |
| `LED R\|G expr` | red or green LED on when the expression is not zero (through the syscall layer) |
| `LCD "text"` / `LCD expr` | show up to 16 characters on the LCD message overlay |
| `REM text`, `END`, `STOP` | comment / stop |

Expressions: `+ - * / %`, comparisons `= <> < > <= >=` (result 0 or 1), `NOT`, `AND`, `OR` (precedence low to high: OR, AND, NOT, comparison, `+ -`, `* / %`, unary minus), parentheses (10 deep), `ABS(x)`, `RND(n)` (0..n-1).

Runtime errors end the task and print the message with the line number: `DIV BY 0 AT 20`, `SYNTAX`, `NO SUCH LINE`, `GOSUB DEPTH`, `RETURN WITHOUT GOSUB`, `NEXT WITHOUT FOR`, `VALUE RANGE`, `TOO DEEP`, `FOR DEPTH`. A `FOR` without a `NEXT` simply runs its body once.

## How it runs
One PROG task runs up to 12 lines per scheduler turn, then yields; `SLEEP` and a full serial ring (it never blocks on `Serial`) also yield. A runaway `10 GOTO 10` therefore cannot freeze the shell or starve other tasks (tested). Task state (`LangRun`, 97 B) is pool memory owned by the task and freed when it ends. Output goes to the serial console only; the LCD shows the program through `LCD` statements, so the editor and viewer are never disturbed.

## Test evidence
- Host: 967 checks (`tests/host/test_lang.cpp`): every operator and precedence rule, wraparound, all statements, each error with its line number, nesting limits, store insert/replace/delete/full/corrupt, a 4,000-operation model test of the store; 19 mutants of the interpreter and store, all killed.
- Device (`python tools/langdev.py`, 31 checks): edit/list/replace/delete, Fibonacci and primes compared with Python, `GOSUB`/`FOR` programs, each error message, `SLEEP 600` measured at about 600 ms, runaway program with another task still counting, `kill all`, memory freed, EEPROM capacity limit, program survives reboot, `LED` through the syscall layer.
- Speed: 6,001 lines in 1.16 s, about 5,200 lines/s. Longest task callback 4.4 ms.
- Not observed on hardware by a person: the `LCD` statement and `LED` on the real LCD and LEDs ([TESTING.md](TESTING.md#physical-verification)).
