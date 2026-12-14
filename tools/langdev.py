"""Device tests for the AdiScript profile.

    python tools/langdev.py [--port PORT]

Needs the profile uploaded:  python tools/upload.py --lang --no-music
Expected outputs are computed here in Python (independent of the firmware's interpreter).
"""
import argparse
import re
import sys
import time

from _common import DEFAULT_PORT, require_port
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    if not cond:
        print(f"[FAIL] {name}  {detail!r}")


def program(s, lines):
    s.cmd("prog new")
    for l in lines:
        out = s.cmd(l)
        if out:
            return out
    return []


def run_collect(s, secs=1.5):
    """Starts the program and returns (pid line, printed lines) after `secs`."""
    s.buf = b""
    s.link.send_keys(b"run prog\r")
    s.pump(secs)
    txt = s.buf.decode("ascii", "replace").replace("\r", "")
    lines = [l for l in txt.split("\n") if l and not l.startswith("adi@uno") and not l.startswith("run prog")]
    return lines


def run(port):
    s = Session(port)
    # ---- editing ------------------------------------------------------------------------------------------------
    check("fresh board: no program", s.cmd("prog list") == ["NO PROGRAM"])
    check("run without a program is refused", s.cmd("run prog")[0].startswith("NO PROGRAM"))
    check("lines are accepted silently", s.cmd("20 print 2") == [] and s.cmd("10 print 1") == [] and s.cmd("30 print 3") == [])
    check("listing is sorted by line number", s.cmd("prog list") == ["10 print 1", "20 print 2", "30 print 3"], s.cmd("prog list"))
    s.cmd("20 print 22222")
    check("replacing a line", s.cmd("prog list")[1] == "20 print 22222")
    s.cmd("20")
    check("deleting a line", s.cmd("prog list") == ["10 print 1", "30 print 3"])
    check("bad line number", s.cmd("99999 x") == ["BAD LINE NUMBER (1..65535)"] and s.cmd("0 x") == ["BAD LINE NUMBER (1..65535)"])
    check("line too long", s.cmd("1 " + "x" * 61) == ["LINE TOO LONG (max 60)"])
    st = s.cmd("prog stat")
    check("prog stat", st[0] == "LINES 2" and st[1].startswith("BYTES ") and st[1].endswith("/1020"), st)

    # ---- running real programs; expected output computed in Python -------------------------------------------------
    program(s, ["10 A=0", "20 B=1", "30 FOR I=1 TO 15", "40 PRINT A", "50 T=A+B", "60 A=B", "70 B=T", "80 NEXT I"])
    fib, a, b = [], 0, 1
    for _ in range(15):
        fib.append(str(a)); a, b = b, a + b
    out = run_collect(s, 1.5)
    check("fibonacci output equals Python's", [l for l in out if l.isdigit()] == fib, out)
    check("the task shows PID and ends with PROGRAM DONE", any(l.startswith("PID") for l in out) and any("PROGRAM DONE" in l for l in out), out)

    program(s, ["10 FOR N=2 TO 60", "20 P=1", "30 D=2", "40 IF D*D>N THEN 90", "50 IF N%D<>0 THEN 70", "60 P=0", "65 GOTO 90", "70 D=D+1", "80 GOTO 40", "90 IF P=0 THEN 110", "100 PRINT N", "110 NEXT N"])
    primes = [str(n) for n in range(2, 61) if all(n % d for d in range(2, int(n ** 0.5) + 1))]
    out = run_collect(s, 2.5)
    check("primes below 61 equal Python's", [l for l in out if l.isdigit()] == primes, out)

    program(s, ["10 GOSUB 100", "20 PRINT S", "30 END", "100 FOR I=1 TO 100", "110 S=S+I*I", "120 NEXT I", "130 RETURN"])
    out = run_collect(s, 1.5)
    check("sum of squares 1..100 wraps like int16", str(((sum(i * i for i in range(1, 101)) + 32768) % 65536) - 32768) in out, out)

    program(s, ["10 PRINT 5/0"])
    out = run_collect(s, 1)
    check("division by zero is reported with its line", "DIV BY 0 AT 10" in out, out)
    program(s, ["10 GOTO 77"])
    check("missing line", "NO SUCH LINE AT 10" in run_collect(s, 1))
    program(s, ["10 PRINT 1 +"])
    check("syntax error", "SYNTAX AT 10" in run_collect(s, 1))
    program(s, ["10 GOSUB 10"])
    check("gosub depth", "GOSUB DEPTH AT 10" in run_collect(s, 1))

    # ---- scheduling: SLEEP does not block, runaway programs do not freeze the shell, kill works -------------------------
    program(s, ["10 PRINT 1", "20 SLEEP 600", "30 PRINT 2", "40 END"])
    s.buf = b""
    t0 = time.monotonic()
    s.link.send_keys(b"run prog\r")
    seen = {}
    while time.monotonic() - t0 < 3:
        s.buf += s.link.poll()
        txt = s.buf.decode("ascii", "replace").replace("\r", "")
        for tok in ("1", "2"):
            if tok not in seen and re.search(r"(^|\n)%s\n" % tok, txt):
                seen[tok] = time.monotonic() - t0
        time.sleep(0.002)
    check("SLEEP 600 separates the two prints by about 600 ms", "1" in seen and "2" in seen and 0.5 <= seen["2"] - seen["1"] <= 0.9, seen)

    program(s, ["10 GOTO 10"])
    out = run_collect(s, 0.5)
    pid = [re.search(r"PID (\d+)", l).group(1) for l in out if l.startswith("PID")]
    check("runaway program starts", bool(pid), out)
    t0 = time.monotonic()
    ps = s.cmd("ps")
    check("shell answers while a runaway program runs", time.monotonic() - t0 < 1.0 and any("PROG" in l for l in ps), ps)
    s.cmd("run count 100")
    time.sleep(1.2)
    n = [int(m.group(1)) for l in s.cmd("ps") for m in [re.search(r"n=(\d+)", l)] if m]
    check("a COUNT task keeps counting beside it (fair scheduling)", n and n[0] >= 8, n)
    mem = s.cmd("mem")
    check("program state is task-owned pool memory (4 blocks)", "ALLOC: 4 blk" in mem or "ALLOC: 5 blk" in mem, mem)
    st = s.cmd("status")
    tm = [int(re.search(r"(\d+)us", l).group(1)) for l in st if l.startswith("TASKMAX")]
    check("longest task callback is far below the 20 ms overrun limit", tm and tm[0] < 8000, st)
    check("kill all", s.cmd("kill all") == ["KILLED 2 TASKS"])
    check("memory released after the kill", "ALLOC: 0 blk" in s.cmd("mem"))
    stk = [int(re.search(r"(\d+)B", l).group(1)) for l in s.cmd("mem") if l.startswith("STK MIN")]
    check("stack high-water stays healthy", stk and stk[0] >= 250, stk)

    # ---- LED statement through the syscall layer ---------------------------------------------------------------------------
    program(s, ["10 LED G 0", "20 LED R 1"])
    run_collect(s, 0.6)
    st = s.cmd("status")
    check("LED statements reach the LEDs", "GRN: off" in st and "RED: on" in st, st)
    s.cmd("led green auto"); s.cmd("led red auto")

    # ---- numbers: speed ----------------------------------------------------------------------------------------------------
    program(s, ["10 FOR I=1 TO 3000", "20 S=S+I", "30 NEXT I", "40 PRINT S"])
    t0 = time.monotonic()
    s.buf = b""
    s.link.send_keys(b"run prog\r")
    while time.monotonic() - t0 < 30 and b"PROGRAM DONE" not in s.buf:
        s.buf += s.link.poll()
        time.sleep(0.002)
    dt = time.monotonic() - t0
    expect = ((sum(range(1, 3001)) + 32768) % 65536) - 32768
    check("loop result correct", str(expect) in s.buf.decode("ascii", "replace"), s.buf[-80:])
    s.pump(0.5)                                               # let the DONE notification and its prompt arrive before the next command
    print("speed: 3000 iterations (6001 lines) in %.2f s -> %.0f lines/s" % (dt, 6001 / dt))

    # ---- capacity and persistence in EEPROM ----------------------------------------------------------------------------------
    s.cmd("prog new")
    n = 0
    out = []
    while n < 400:
        out = s.cmd("%d rem %s" % (n + 1, "x" * 40))
        if out:
            break
        n += 1
    check("the store fills up and says so", out == ["PROGRAM FULL"] and 15 < n < 30, (n, out))
    check("a refused edit changed nothing", len(s.cmd("prog list")) == n)
    program(s, ["10 print 7", "20 print 8"])
    s.link.send_keys(b"reboot\r")
    s.pump(3)
    s.buf = b""
    s.link.send_keys(bytes([13]))
    s.wait_prompt(5)
    check("the program survives a reboot (EEPROM)", s.cmd("prog list") == ["10 print 7", "20 print 8"], s.cmd("prog list"))
    s.cmd("prog new")
    s.close()
    ok = all(results)
    print(f"{sum(results)}/{len(results)} AdiScript device checks passed")
    return ok


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if run(a.port) else 1)
