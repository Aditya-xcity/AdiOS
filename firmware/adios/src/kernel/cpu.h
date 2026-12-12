// AdiCPU-8: a small virtual CPU with a 64 KB address space, executed by the Arduino (phase 5).
//
// Registers: A (accumulator), B, C (8-bit), BC used as a 16-bit pointer (B = high byte), PC, SP (16-bit), flags Z, C, N.
// Memory: 65,536 bytes reached through CpuEnv.rd/wr. On the board that memory is the laptop's RAM behind the page
// cache (vm_read/vm_write); in the host tests it is an array. A memory fault stops the CPU with CR_FAULT.
// Programs are assembled on the PC (tools/asm.py) and placed in the bridge's memory image; the Arduino fetches,
// decodes and executes every instruction itself.
//
// Opcode map (r: 0 = A, 1 = B, 2 = C):
//   00 NOP   01 HLT
//   10+r LDI r,imm8      14 LXI imm16 (B,C)    15 INX (BC+1)    16 DCX (BC-1)
//   20+3d+s MOV d,s      (20..28)
//   30 LDA a16   31 STA a16   32 LDAX (A <- [BC])   33 STAX ([BC] <- A)
//   40+r ADD   44+r SUB   48+r AND   4C+r OR   50+r XOR   54+r CMP          (A op r; CMP only sets flags)
//   58 ADI i   59 SUI i   5A CPI i   5B ANI i   5C ORI i   5D XRI i
//   60+r INC   64+r DEC
//   70 JMP a16   71 JZ   72 JNZ   73 JC   74 JNC   75 JN   76 JNN
//   78 CALL a16  79 RET  7A+r PUSH r   7E+r POP r
//   90 SHL A (C = old bit 7)   91 SHR A (C = old bit 0)
//   A0 OUT port   A1 IN port      (ports: see CpuEnv)
// Flags: Z = result is zero, N = bit 7 of the result, C = carry (ADD) / borrow (SUB, CMP); logic ops clear C;
// INC/DEC change Z and N only. Pure C++: host unit-tested.
#pragma once
#include <stdint.h>

struct CpuState {
  uint8_t  a, b, c;
  uint16_t pc, sp;
  uint8_t  z, cy, n;
  uint8_t  halted;
  uint32_t count;              // instructions executed
  uint16_t sleep_ms;           // set by OUT 4
};

enum { CR_OK = 0, CR_HALT = 1, CR_FAULT = 2, CR_BADOP = 3 };

struct CpuEnv {
  bool    (*rd)(void* ctx, uint16_t addr, uint8_t* v);     // false = the memory could not be read (link down ...)
  bool    (*wr)(void* ctx, uint16_t addr, uint8_t v);
  void    (*out)(void* ctx, uint8_t port, uint8_t v);       // 0: char, 1: decimal number + newline, 2: red LED, 3: green LED, 4: sleep v*10 ms
  uint8_t (*in)(void* ctx, uint8_t port);                   // 0: free-running tick, 1: random byte
  void*   ctx;
};

void    cpu_reset(CpuState* s, uint16_t pc);
// Executes one instruction. On CR_FAULT / CR_BADOP s->pc points at the offending instruction.
uint8_t cpu_step(CpuState* s, const CpuEnv* env);
