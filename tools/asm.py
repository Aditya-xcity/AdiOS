"""AdiCPU-8 assembler (runs on the PC; the Arduino executes the result).

    python tools/asm.py prog.s [-o prog.bin] [--base 0x0100] [--list]

Syntax (one statement per line, case-insensitive mnemonics, ';' starts a comment):
    label:  LDI A, 10        ; registers A B C; numbers: 10, 0x1F, 'x', label names
            LXI 0x2000       ; 16-bit immediate into B,C
            JNZ label
            .org 0x0100      ; set the address of the following bytes
            .db 1, 2, "text", 0
            .dw 0x1234       ; little-endian
            .equ KEY_UP, 0x10 ; named constant (defined before use)
The output file holds the bytes from the lowest .org to the highest byte used (gaps are zero), so it can be
placed in the bridge memory at that address (terminal.py --image prog.bin@0x0100). Opcode map: cpu.h.
"""
import argparse
import re
import sys

REG = {"A": 0, "B": 1, "C": 2}
# mnemonic -> (opcode, operand kind) ; kinds: none, imm8, imm16, a16, reg (added to opcode), regreg (MOV), port
OPS = {
    "NOP": (0x00, "none"), "HLT": (0x01, "none"),
    "LDI": (0x10, "reg_imm8"), "LXI": (0x14, "imm16"), "INX": (0x15, "none"), "DCX": (0x16, "none"),
    "MOV": (0x20, "regreg"),
    "LDA": (0x30, "a16"), "STA": (0x31, "a16"), "LDAX": (0x32, "none"), "STAX": (0x33, "none"),
    "ADD": (0x40, "reg"), "SUB": (0x44, "reg"), "AND": (0x48, "reg"), "OR": (0x4C, "reg"), "XOR": (0x50, "reg"), "CMP": (0x54, "reg"),
    "ADI": (0x58, "imm8"), "SUI": (0x59, "imm8"), "CPI": (0x5A, "imm8"), "ANI": (0x5B, "imm8"), "ORI": (0x5C, "imm8"), "XRI": (0x5D, "imm8"),
    "INC": (0x60, "reg"), "DEC": (0x64, "reg"),
    "JMP": (0x70, "a16"), "JZ": (0x71, "a16"), "JNZ": (0x72, "a16"), "JC": (0x73, "a16"), "JNC": (0x74, "a16"), "JN": (0x75, "a16"), "JNN": (0x76, "a16"),
    "CALL": (0x78, "a16"), "RET": (0x79, "none"), "PUSH": (0x7A, "reg"), "POP": (0x7E, "reg"),
    "SHL": (0x90, "none"), "SHR": (0x91, "none"),
    "OUT": (0xA0, "imm8"), "IN": (0xA1, "imm8"),
}


class AsmError(Exception):
    pass


def split_args(text):
    out, cur, q = [], "", None
    for ch in text:
        if q:
            cur += ch
            if ch == q:
                q = None
        elif ch in "\"'":
            q = ch
            cur += ch
        elif ch == ",":
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def strip_comment(raw):
    q = None
    for i, ch in enumerate(raw):
        if q:
            if ch == q:
                q = None
        elif ch in "\"'":
            q = ch
        elif ch == ";":
            return raw[:i]
    return raw


def value(tok, syms, pc_known=True):
    tok = tok.strip()
    if re.fullmatch(r"0[xX][0-9A-Fa-f]+", tok):
        return int(tok, 16)
    if re.fullmatch(r"-?\d+", tok):
        return int(tok)
    if re.fullmatch(r"'.'", tok):
        return ord(tok[1])
    if re.fullmatch(r"[A-Za-z_]\w*", tok):
        if tok.upper() in syms or tok in syms:
            return syms.get(tok, syms.get(tok.upper()))
        if pc_known:
            raise AsmError(f"unknown symbol {tok!r}")
        return 0
    raise AsmError(f"bad value {tok!r}")


def assemble(text, base=0x0100):
    """Returns (dict address->byte, symbols). Two passes: sizes first, then values."""
    lines = []
    for n, raw in enumerate(text.splitlines(), 1):
        line = strip_comment(raw)
        line = line.strip()
        if line:
            lines.append((n, line))
    syms = {}
    mem = {}
    for pass_no in (1, 2):
        pc = base
        mem = {}
        for n, line in lines:
            try:
                m = re.match(r"^([A-Za-z_]\w*):\s*(.*)$", line)
                if m:
                    if pass_no == 1:
                        if m.group(1) in syms:
                            raise AsmError(f"duplicate label {m.group(1)!r}")
                        syms[m.group(1)] = pc
                    line = m.group(2)
                if not line:
                    continue
                head, _, rest = line.partition(" ")
                head = head.strip()
                args = split_args(rest)
                emit = []
                if head.lower() == ".org":
                    pc = value(args[0], syms, pass_no == 2) & 0xFFFF
                    continue
                if head.lower() == ".equ":                       # .equ NAME, value  (a constant; value may use earlier constants)
                    if len(args) != 2 or not re.fullmatch(r"[A-Za-z_]\w*", args[0]):
                        raise AsmError(".equ needs: NAME, value")
                    if pass_no == 1:
                        if args[0] in syms:
                            raise AsmError(f"duplicate symbol {args[0]!r}")
                        syms[args[0]] = value(args[1], syms, True)
                    continue
                if head.lower() == ".db":
                    for a in args:
                        if a.startswith('"'):
                            emit += [ord(ch) for ch in a.strip('"')]
                        else:
                            v = value(a, syms, pass_no == 2)
                            if not -128 <= v <= 255:
                                raise AsmError(f"byte out of range: {a}")
                            emit.append(v & 0xFF)
                elif head.lower() == ".dw":
                    for a in args:
                        v = value(a, syms, pass_no == 2) & 0xFFFF
                        emit += [v & 0xFF, v >> 8]
                else:
                    mn = head.upper()
                    if mn not in OPS:
                        raise AsmError(f"unknown mnemonic {head!r}")
                    op, kind = OPS[mn]
                    if kind == "none":
                        if args:
                            raise AsmError(f"{mn} takes no operand")
                        emit = [op]
                    elif kind == "reg":
                        if len(args) != 1 or args[0].upper() not in REG:
                            raise AsmError(f"{mn} needs a register A, B or C")
                        emit = [op + REG[args[0].upper()]]
                    elif kind == "reg_imm8":
                        if len(args) != 2 or args[0].upper() not in REG:
                            raise AsmError(f"{mn} needs: register, value")
                        v = value(args[1], syms, pass_no == 2)
                        if not -128 <= v <= 255:
                            raise AsmError(f"value out of range for 8 bits: {args[1]}")
                        emit = [op + REG[args[0].upper()], v & 0xFF]
                    elif kind == "regreg":
                        if len(args) != 2 or args[0].upper() not in REG or args[1].upper() not in REG:
                            raise AsmError("MOV needs two registers")
                        emit = [op + REG[args[0].upper()] * 3 + REG[args[1].upper()]]
                    elif kind == "imm8":
                        if len(args) != 1:
                            raise AsmError(f"{mn} needs one value")
                        v = value(args[0], syms, pass_no == 2)
                        if not -128 <= v <= 255:
                            raise AsmError(f"value out of range for 8 bits: {args[0]}")
                        emit = [op, v & 0xFF]
                    else:                                              # imm16 / a16
                        if len(args) != 1:
                            raise AsmError(f"{mn} needs one address")
                        v = value(args[0], syms, pass_no == 2)
                        if not 0 <= v <= 0xFFFF:
                            raise AsmError(f"address out of range: {args[0]}")
                        emit = [op, v & 0xFF, v >> 8]
                for b in emit:
                    if pc > 0xFFFF:
                        raise AsmError("program runs past 0xFFFF")
                    mem[pc] = b
                    pc += 1
            except AsmError as e:
                raise AsmError(f"line {n}: {e}") from None
    return mem, syms


def image(mem):
    if not mem:
        return 0, b""
    lo, hi = min(mem), max(mem)
    return lo, bytes(mem.get(a, 0) for a in range(lo, hi + 1))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("source")
    ap.add_argument("-o", "--output")
    ap.add_argument("--base", type=lambda s: int(s, 0), default=0x0100)
    ap.add_argument("--list", action="store_true", help="print the symbol table and a hex dump")
    a = ap.parse_args()
    try:
        mem, syms = assemble(open(a.source).read(), a.base)
    except AsmError as e:
        sys.exit(f"asm: {e}")
    org, data = image(mem)
    out = a.output or a.source.rsplit(".", 1)[0] + ".bin"
    open(out, "wb").write(data)
    print(f"{out}: {len(data)} bytes at 0x{org:04X}  (terminal.py --image {out}@0x{org:04X})")
    if a.list:
        for k, v in sorted(syms.items(), key=lambda kv: kv[1]):
            print(f"  {k:<12} 0x{v:04X}")
        for i in range(0, len(data), 16):
            print(f"  {org + i:04X}  " + " ".join(f"{b:02X}" for b in data[i:i + 16]))
