# AdiCPU-8: the virtual CPU

An 8-bit teaching CPU with a **64 KB address space**, executed instruction by instruction **on the Arduino**. Its memory is the laptop's RAM, reached through the Arduino's own page cache (FIFO/LRU, write-back); the laptop never decodes or runs anything. Profile: `python tools/upload.py --cpu`. It needs the link, so it is its own image ([ARCHITECTURE.md](ARCHITECTURE.md#firmware-profiles)).

## Why it is worth having (and its limits)
A 64 KB machine cannot exist in 2 KB of SRAM; with external memory it can, and the cache turns it into a lesson in locality: code and stack pages are fetched on demand, and a cache miss costs about 3.6 ms against 49 us for a hit. It is a trainer, not a fast CPU: measured **8,400 instructions per second** as a task with cache hits (every byte goes through a 49 us `vm_read`; an instruction-word prefetch would roughly triple it; not implemented).

## Machine
Registers `A` (accumulator), `B`, `C` (8-bit; `BC` is a 16-bit pointer, `B` high), `PC`, `SP` (16-bit, starts at 0xFFFF, grows down), flags `Z` `C` `N`. Programs start at 0x0100 by default.

| Opcode | Mnemonic | Effect |
|---|---|---|
| 00 / 01 | `NOP` / `HLT` | |
| 10+r | `LDI r,imm8` | r = A,B,C |
| 14 / 15 / 16 | `LXI imm16` / `INX` / `DCX` | load BC / BC+1 / BC-1 |
| 20..28 | `MOV d,s` | register copy |
| 30 / 31 | `LDA a16` / `STA a16` | A from / to memory |
| 32 / 33 | `LDAX` / `STAX` | A from / to the address in BC |
| 40+r, 44+r, 48+r, 4C+r, 50+r, 54+r | `ADD SUB AND OR XOR CMP` r | A op r (`CMP` sets flags only) |
| 58..5D | `ADI SUI CPI ANI ORI XRI` imm8 | immediate forms |
| 60+r / 64+r | `INC r` / `DEC r` | Z and N only |
| 70..76 | `JMP JZ JNZ JC JNC JN JNN a16` | |
| 78 / 79 | `CALL a16` / `RET` | return address pushed high byte first |
| 7A+r / 7E+r | `PUSH r` / `POP r` | |
| 90 / 91 | `SHL` / `SHR` | A shifted, carry = bit shifted out |
| A0 / A1 | `OUT port` / `IN port` | ports below |

Flags: `Z` result zero, `N` bit 7 of the result, `C` carry (ADD) or borrow (SUB, CMP, so `C` = A < operand); logic operations clear `C`. Any other byte is a **bad opcode** and stops the CPU at that instruction.

Ports 5..10 and `IN 2` (LCD, keys, tone) exist in the `--cpu --gfx` profile and are described in [GRAPHICS.md](GRAPHICS.md).

Ports: `OUT 0` print character (a line is flushed at newline), `OUT 1` print A as a decimal number and newline, `OUT 2` red LED, `OUT 3` green LED (A nonzero = on), `OUT 4` sleep A x 10 ms without blocking the board; `IN 0` free-running tick, `IN 1` pseudo-random byte.

## Using it
1. Assemble on the PC: `python tools/asm.py programs/cpu/fib.s` (labels, `.org`, `.db` with strings, `.dw`, errors with line numbers). Examples in `programs/cpu/`.
2. Start the bridge with the image and a defined RAM: `python tools/terminal.py --ram64k --image programs/cpu/fib.bin@0x0100`. (A page the peripheral has never stored reads as `NO DATA`; `--ram64k` defines the first 64 KB as zeros so stacks and data work.)
3. On the board: `link up`, then `run cpu [ADDR]` (a scheduler task; output appears like any task output; it ends with `HALTED @0105`, `BAD OP @0101` or `MEM FAULT @0100`).
4. Trainer: `cpu reset [ADDR]`, `cpu step [N]` (runs N instructions in the shell and prints the registers; the LCD shows `A=0D B=0D C=0A` / `PC=0106 Z0C0N0`), `cpu regs`, `cpu mem ADDR [LEN]`.

Every `run cpu` / `cpu reset` forgets clean cached pages, so a program image changed on the PC is fetched afresh.

## Behaviour under failure
- A memory fault (page not stored, link down on a cache miss) stops the CPU with the address of the instruction that failed; the instruction's stack effect is undone.
- If the link drops the task ends with `LINK DOWN` instead of hanging the board (tested: mute the bridge, the board falls back to 9600 and the task is `END`). An access that is already in flight can block for up to 3 s (three 1 s attempts) before it fails: this is the link layer's bound, not the CPU's.
- The task runs at most 64 instructions or 3 ms per scheduler turn. Longest callback measured: 7.6 ms (a cache miss on top of the time box).

## Test evidence
- Host (`tests/host/test_cpu.cpp`, 3,569 checks): every ALU instruction against an independently written reference for all operand pairs, all MOVs, INC/DEC for every value, jumps and flags, shifts for every byte, ports, stack, nested CALL/RET, faults and bad opcodes, a 3,000-round fuzz; 14 mutants, all killed.
- Cross-language (`tests/host/test_asm.py`): the Python assembler's output is executed by the C++ CPU (multiply, Fibonacci, string output through CALL, an ALU/stack/shift program) and compared with hand-computed results; 5 assembler error cases carry line numbers.
- Device (`python tools/cpudev.py`, 26 checks on the board): the four programs above run as tasks, bad opcode, MEM FAULT on an unstored page and recovery once stored, single-step register values, `cpu mem`, 40-deep recursion whose stack spills through the page cache, another task counting beside a looping CPU, link loss, speed measurement.
- Not observed on hardware by a person: the LCD trainer view and the LED outputs ([TESTING.md](TESTING.md#physical-verification)).
