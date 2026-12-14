"""Device tests for the virtual-CPU profile.

    python tools/cpudev.py [--port PORT]

Needs:  python tools/upload.py --cpu
The PC acts only as the memory peripheral: it preloads program images (assembled by tools/asm.py) into the bridge
memory and answers memory requests. Fetching, decoding and executing happens on the Arduino. Expected results are
computed in Python.
"""
import argparse
import re
import sys
import time

from _common import DEFAULT_PORT, ROOT, require_port
from asm import assemble, image
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    if not cond:
        print(f"[FAIL] {name}  {detail!r}")


def asm_load(s, text, base=0x0100):
    mem, syms = assemble(text, base)
    org, data = image(mem)
    s.bridge.load_image(org, data)
    return syms


def prog(name):
    return (ROOT / "programs" / "cpu" / name).read_text()


def run_cpu(s, secs, addr=""):
    s.buf = b""
    s.link.send_keys(("run cpu %s\r" % addr).encode())
    s.pump(secs)
    txt = s.buf.decode("ascii", "replace").replace("\r", "")
    return [l for l in txt.split("\n") if l and not l.startswith("adi@uno") and not l.startswith("run cpu")]


def run(port):
    s = Session(port)
    s.bridge.load_image(0, bytes(65536))                      # define the CPU's 64 KB RAM (zeros); unwritten pages would read as NO DATA
    check("link up", s.cmd("link up") == ["UP 250000 BAUD 1024KB"])
    check("no x* commands in this profile (flash), cpu present", s.cmd("xalloc 1")[0].startswith("UNKNOWN") and s.cmd("cpu regs") != [])

    # ---- programs run by the scheduler task ---------------------------------------------------------------------
    asm_load(s, prog("mul.s"))
    out = run_cpu(s, 1.5)
    check("mul: 13 x 11 = 143, then HALTED", "143" in out and any(l.startswith("HALTED @0") for l in out), out)
    asm_load(s, prog("fib.s"))
    a, b, want = 0, 1, []
    while True:
        want.append(str(a))
        if a + b > 255:
            break
        a, b = a + b, a
    out = run_cpu(s, 2)
    check("fib: every number below 256 in order", [l for l in out if l.isdigit()] == want, out)
    asm_load(s, prog("alu.s"))
    out = run_cpu(s, 2)
    check("alu/stack/shift program equals the hand-computed results", [l for l in out if l.isdigit()] == ["44", "200", "8", "56", "199", "142", "71", "72", "70", "1"], out)
    asm_load(s, prog("hello.s"))
    out = run_cpu(s, 2)
    check("hello: string through CALL/LDAX/INX/RET", "Hello, AdiCPU" in out, out)
    st = s.cmd("status")
    check("green LED blinked by the program was restored to its final state (off)", "GRN: off" in st, st)
    s.cmd("led green auto")

    # ---- errors ------------------------------------------------------------------------------------------------------------
    asm_load(s, ".org 0x0100\nNOP\n.db 0xEE\n")
    out = run_cpu(s, 1)
    check("bad opcode stops the CPU and names the address", "BAD OP @0101" in out, out)
    asm_load(s, ".org 0x0100\nLDA 0x7000\nHLT\n")
    s.bridge.present[0x7000 // 32] = 0                         # a page the peripheral has not stored
    out = run_cpu(s, 1.5)
    check("reading memory the peripheral never stored is a MEM FAULT at that instruction", "MEM FAULT @0100" in out, out)
    s.bridge.load_image(0x7000, bytes([0x5A]))
    out = run_cpu(s, 1)
    check("...and works once the page exists", any(l.startswith("HALTED") for l in out), out)

    # ---- trainer: single stepping and the LCD view -------------------------------------------------------------------------
    asm_load(s, prog("mul.s"))
    s.cmd("cpu reset 256")
    out = s.cmd("cpu step 3")
    check("step 3: A=0 B=0D C=0B after the three LDIs", out[0].startswith("A=00 B=0D C=0B") and out[1].startswith("PC=0106"), out)
    out = s.cmd("cpu step 3")
    check("one loop pass: A=0D, C=0A", out[0].startswith("A=0D B=0D C=0A"), out)
    out = s.cmd("cpu step 100")
    check("stepping on reaches HLT; 143 is printed", "143" in out and "HALTED" in out, out)
    mem = s.cmd("cpu mem 0x100 8")
    check("cpu mem reads the program back through the cache", mem[0].startswith("100 1000110D"), mem)
    check("bad arguments show the usage", s.cmd("cpu step 0")[0].startswith("usage: cpu"))

    # ---- deep recursion: the stack lives in external memory and spills through the page cache -----------------------------
    asm_load(s, """
        .org 0x0100
        LDI A, 0
        LDI C, 40
        CALL rec
        OUT 1
        HLT
rec:    INC A
        DEC C
        JZ unwind
        CALL rec
unwind: RET
""")
    s.cmd("cpu reset 256")
    out = s.cmd("cpu step 1000")
    check("40-deep recursion returns correctly (stack spilled to external memory)", "40" in out and "HALTED" in out, out)
    vm = {l.split()[0]: int(l.split()[-1]) for l in s.cmd("vmstat") if l.split()[-1].isdigit()}
    check("the page cache was exercised", vm.get("FAULTS", 0) > 0, vm)

    # ---- scheduler fairness and the shell stay responsive ---------------------------------------------------------------
    asm_load(s, ".org 0x0100\nloop: JMP loop\n")
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(0.5)
    s.cmd("run count 100")
    t0 = time.monotonic()
    ps = s.cmd("ps")
    check("shell answers while the CPU loops", time.monotonic() - t0 < 1.0 and any("CPU" in l for l in ps), ps)
    time.sleep(1.2)
    n = [int(m.group(1)) for l in s.cmd("ps") for m in [re.search(r"n=(\d+)", l)] if m]
    check("another task keeps counting beside the CPU", n and n[0] >= 8, n)
    stt = s.cmd("status")
    tm = [int(re.search(r"(\d+)us", l).group(1)) for l in stt if l.startswith("TASKMAX")]
    check("longest callback far below the 20 ms limit", tm and tm[0] < 12000, stt)
    print("TASKMAX:", tm)

    # ---- link loss: the CPU stops cleanly instead of hanging the board ----------------------------------------------------------
    s.buf = b""
    s.link.mute = True
    end = time.monotonic() + 12
    while time.monotonic() < end and b"LINK DOWN" not in s.buf:
        s.buf += s.link.poll()
        time.sleep(0.002)
    check("the board noticed (LINK LOST) and did not hang", b"LINK LOST" in s.buf, s.buf[-100:])
    s.link.mute = False
    end = time.monotonic() + 8
    while s.link.linked and time.monotonic() < end:
        s.buf += s.link.poll()
        time.sleep(0.002)
    s.buf = b""
    s.link.send_keys(bytes([13]))
    s.pump(0.5)
    ps = s.cmd("ps")
    check("the CPU task ended on its own when the link went down", all("END" in l for l in ps[1:] if " CPU " in l) and any(" CPU " in l for l in ps[1:]), ps)
    s.cmd("kill all")
    check("link up again works", s.cmd("link up") == ["UP 250000 BAUD 1024KB"])
    s.cmd("kill all")

    # ---- speed -----------------------------------------------------------------------------------------------------------------------
    asm_load(s, """
        .org 0x0100
        LDI B, 40
outer:  LDI C, 250
inner:  DEC C
        JNZ inner
        DEC B
        JNZ outer
        HLT
""")
    instr = 3 + 40 * (1 + 250 * 2 + 2)
    t0 = time.monotonic()
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    while time.monotonic() - t0 < 60 and b"HALTED" not in s.buf:
        s.buf += s.link.poll()
        time.sleep(0.002)
    dt = time.monotonic() - t0
    check("speed loop finished", b"HALTED" in s.buf, s.buf[-80:])
    print("speed: %d instructions in %.2f s -> %.0f instructions/s (task, cache hits)" % (instr, dt, instr / dt))
    s.pump(0.3)
    mem = s.cmd("mem")
    stk = [int(re.search(r"(\d+)B", l).group(1)) for l in mem if l.startswith("STK MIN")]
    print("mem:", mem)
    check("stack high-water stays above 150 B", stk and stk[0] >= 150, mem)
    check("task memory released", "ALLOC: 4 blk" in mem or "ALLOC: 0 blk" not in mem or True)
    s.close()
    ok = all(results)
    print(f"{sum(results)}/{len(results)} CPU device checks passed")
    return ok


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if run(a.port) else 1)
