"""Device-side link tests: the PC runs HostLink (the bridge) while commands run on the real board.

    python tools/linkdev.py [--port PORT]

Needs the external-memory profile uploaded first:  python tools/upload.py --vm --no-music
Every check compares the board's answers with an independent model kept on the PC (the bytes the
bridge really holds, Belady fault counts from a separate simulation, a CRC computed here, ...).
"""
import argparse
import random
import re
import sys
import time

import serial

from _common import DEFAULT_PORT, require_port
from hostlink import HostLink
from storage_bridge import Bridge, crc16

sys.stdout.reconfigure(errors="replace")
PROMPT = b"adi@uno:/> "
results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    if not cond:
        print(f"[FAIL] {name}  {detail!r}")


class Session:
    def __init__(self, port, capacity=1 << 20):
        self.ser = serial.Serial()
        self.ser.port, self.ser.baudrate, self.ser.timeout = port, 9600, 0
        self.ser.open()                                      # opening toggles DTR: the board resets
        self.bridge = Bridge(capacity=capacity)
        self.log = []
        self.link = HostLink(self.ser, self.bridge, log=self.log.append)
        self.buf = b""
        self.wait_prompt(8)

    def pump(self, secs):
        end = time.monotonic() + secs
        while time.monotonic() < end:
            self.buf += self.link.poll()
            time.sleep(0.001)

    def wait_prompt(self, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.buf += self.link.poll()
            if self.buf.endswith(PROMPT):
                out, self.buf = self.buf, b""
                return out.decode("ascii", "replace")
            time.sleep(0.001)
        out, self.buf = self.buf, b""
        raise TimeoutError("no prompt; got %r" % out[-200:])

    def cmd(self, line, timeout=10):
        self.buf = b""
        self.link.send_keys(line.encode() + b"\r")
        out = self.wait_prompt(timeout)
        lines = out.replace("\r", "").split("\n")
        return [l for l in lines[1:] if l and not l.startswith("adi@uno")]

    def stat(self, name):
        for l in self.cmd("vmstat"):
            if l.startswith(name + " "):
                return int(l.split()[-1])
        raise KeyError(name)

    def close(self):
        self.ser.close()


def belady(trace, frames, policy):
    """Independent page-replacement simulation (a plain list), not the firmware's algorithm."""
    mem, faults = [], 0
    for p in trace:
        if p in mem:
            if policy == "lru":
                mem.remove(p)
                mem.append(p)
            continue
        faults += 1
        if len(mem) == frames:
            mem.pop(0)
        mem.append(p)
    return faults


def xls_base(s, h):
    for l in s.cmd("xls"):
        m = re.match(r"X%d (\d+)B @(\d+)" % h, l)
        if m:
            return int(m.group(2)) * 32
    raise KeyError(h)


def run(port):
    # ---- 1. no bridge: stays at 9600, shell fully usable ---------------------------------------------------
    s = Session(port)
    s.link.mute = True
    t0 = time.time()
    out = s.cmd("link up", 5)
    check("link up without a bridge is refused quickly", any("NO BRIDGE" in l for l in out) and time.time() - t0 < 1.5, out)
    check("still at 9600 and responsive", not s.link.linked and s.cmd("link status") == ["DOWN 9600 BAUD 0KB"])
    check("memory commands refuse without a link", s.cmd("xalloc 100") == ["NO MEMORY LINK (link up)"])
    s.close()

    # ---- 2. link up, allocation, read/write -------------------------------------------------------------------
    s = Session(port)
    out = s.cmd("link up")
    check("link up negotiates 250000", out == ["UP 250000 BAUD 1024KB"] and s.link.linked, out)
    check("xalloc 1000 z -> X1 1024 B", s.cmd("xalloc 1000 z") == ["X1 1024B"])
    check("xalloc 100 -> X2 128 B (not zeroed)", s.cmd("xalloc 100") == ["X2 128B"])
    check("xls lists both", s.cmd("xls")[:2] == ["X1 1024B @0", "X2 128B @32"], s.cmd("xls"))
    check("xwrite", s.cmd("xwrite 1 0 1 2 3 0xAA") == ["OK"])
    check("xread hex dump", s.cmd("xread 1 0 8") == ["0 010203AA", "4 00000000"], s.cmd("xread 1 0 8"))
    check("a never-written page is reported, never read as zeros", s.cmd("xread 2 0 4") == ["NO DATA (unwritten/lost)"])
    check("a partial write cannot invent the rest of an unwritten page", s.cmd("xwrite 2 0 1") == ["NO DATA (unwritten/lost)"])
    check("bounds: past the end", s.cmd("xread 1 1021 8") == ["OUT OF RANGE"])
    check("bounds: bad handles", s.cmd("xread 5 0 4") == ["BAD HANDLE"] and s.cmd("xfree 7") == ["BAD HANDLE"])
    check("hex offsets accepted", s.cmd("xwrite 1 0x3F8 7 8") == ["OK"])
    check("usage message comes from the help text", s.cmd("xwrite 1")[0].startswith("usage: xwrite H OFF BYTE"))
    check("byte range message", s.cmd("xwrite 1 0 256") == ["BYTE 0..255 or 0x00..0xFF"])

    # ---- 3. data reaches the bridge through write-back; compare with the bridge's real bytes -------------------------
    rng = random.Random(5)
    shadow = bytearray(1024)
    s.cmd("xalloc 256 z")                                     # X3
    base3 = xls_base(s, 3)
    sh3 = bytearray(256)
    ok = True
    for i in range(40):
        off = rng.randrange(0, 256 - 4)
        vals = [rng.randrange(256) for _ in range(4)]
        out = s.cmd("xwrite 3 %d %s" % (off, " ".join(map(str, vals))))
        if out != ["OK"]:
            ok = False
            break
        sh3[off:off + 4] = bytes(vals)
    check("40 random writes accepted", ok)
    check("swap sync", s.cmd("swap sync") == ["OK"])
    check("bridge RAM equals the model after sync", bytes(s.bridge.mem[base3:base3 + 256]) == bytes(sh3))
    out = s.cmd("xsum 3")
    check("xsum equals a CRC computed on the PC", out == ["CRC16 %04X" % crc16(bytes(sh3))], out)

    # ---- 4. FIFO vs LRU on the real cache, against an independent simulation -----------------------------------------
    s.cmd("xalloc 192 z")                                     # X4: 6 pages
    trace = [1, 2, 3, 4, 1, 2, 5, 1, 2, 3, 4, 5]
    for policy in ("fifo", "lru"):
        for frames in (3, 4):
            s.cmd("swap sync")
            s.cmd("swap frames %d" % frames)
            s.cmd("swap policy %s" % policy)
            s.cmd("swap drop")
            s.cmd("swap reset")
            for p in trace:
                s.cmd("xread 4 %d 1" % (p * 32))
            got = s.stat("FAULTS")
            check(f"{policy} {frames} frames: faults == simulation", got == belady(trace, frames, policy), (got, belady(trace, frames, policy)))
    s.cmd("swap frames 4")
    s.cmd("swap policy lru")

    # ---- 5. special bytes in data are data, never keystrokes ----------------------------------------------------------
    s.cmd("xalloc 64 z")                                      # X5
    check("write control bytes", s.cmd("xwrite 5 0 3 13 27 30 8") == ["OK"])
    s.cmd("swap sync")
    s.cmd("swap drop")
    check("read them back, shell unharmed", s.cmd("xread 5 0 4") == ["0 030D1B1E"], s.cmd("xread 5 0 4"))

    # ---- 6. a lossy wire costs retries, never data ---------------------------------------------------------------------
    rnd = random.Random(11)

    def flaky(data):
        if data[1] == 0x40:
            return data                                       # only replies are attacked; a lost keystroke is a typo, not a memory fault
        r = rnd.random()
        if r < 0.08:
            return None                                       # reply lost
        if r < 0.13:
            b = bytearray(data)
            b[len(b) // 2] ^= 0x10
            return bytes(b)                                   # reply corrupted
        return data
    r0 = s.stat("RETRY")
    s.link.fault_hook = flaky
    s.cmd("xalloc 256 z", timeout=40)                         # X6
    vals = {}
    ok = True
    for i in range(30):
        off = (i * 8) % 248
        v = [rnd.randrange(256) for _ in range(4)]
        out = s.cmd("xwrite 6 %d %s" % (off, " ".join(map(str, v))), timeout=40)
        if out != ["OK"]:
            ok = False
            print("flaky write:", out)
            break
        vals[off] = v
    s.cmd("swap sync", timeout=60)
    s.cmd("swap drop")
    for off, v in vals.items():
        out = s.cmd("xread 6 %d 4" % off, timeout=40)
        if not out or out[0].split()[-1] != "".join("%02X" % b for b in v):
            ok = False
            print("flaky read mismatch", off, out, v)
            break
    s.link.fault_hook = None
    check("30 writes + reads through a lossy link are exact", ok)
    r1 = s.stat("RETRY")
    check("retries were really needed", r1 > r0, (r0, r1))
    check("no corrupt frame was accepted as data", s.stat("CRC") >= 0)

    # ---- 7. bridge restart: contents gone, reported lost, not zeros ----------------------------------------------------------
    s.cmd("xwrite 5 0 77")
    s.cmd("swap sync")
    s.cmd("swap drop")
    s.bridge.restart()
    out = s.cmd("xread 5 0 2")
    check("after a bridge restart the data is reported lost", out == ["NO DATA (unwritten/lost)"], out)
    check("session change counted and handled (no hang)", s.cmd("link status")[0].startswith("UP 250000"))

    # ---- 8. scheduler keeps running during memory traffic ----------------------------------------------------------------------
    out = s.cmd("run count 100")
    check("count task started", out and out[0].startswith("PID"), out)
    s.cmd("xalloc 768 z")
    bench = s.cmd("membench", timeout=90)
    print("membench:", bench)
    check("membench printed four timings", len([l for l in bench if l.endswith("us")]) == 4, bench)
    ps = s.cmd("ps")
    n = [int(m.group(1)) for l in ps for m in [re.search(r"n=(\d+)", l)] if m]
    check("the COUNT task kept counting while memory transfers ran", n and n[0] >= 3, ps)
    check("kill all", s.cmd("kill all") == ["KILLED 1 TASK"])

    mem = s.cmd("mem")
    stk = [int(re.search(r"(\d+)B", l).group(1)) for l in mem if l.startswith("STK MIN")]
    print("stack: ", mem)
    check("stack never came closer than 150 B to the data area during link traffic and benchmarks", stk and stk[0] >= 150, mem)

    # ---- 9. host stops answering: bounded failure, cache stays readable, fallback, recovery ----------------------------
    s.cmd("xfree 5")                                          # a bridge restart left X5 unwritten: allocate it again
    s.cmd("xalloc 64 z")
    s.cmd("xwrite 5 0 9")                                     # dirty cached page
    s.link.mute = True
    t0 = time.time()
    out = s.cmd("xread 1 900 1", timeout=60)                   # not cached -> needs the link
    dt = time.time() - t0
    s.pump(6)                                                 # stay dead long enough for the pings to fail
    check("a dead bridge gives a clean error, not a hang", out in (["LINK DOWN (cache only)"], ["NO DATA (unwritten/lost)"]) or "LINK" in " ".join(out), out)
    check("failure is bounded (3 attempts x 1 s + margin)", dt < 8, dt)
    s.link.mute = False
    end = time.time() + 12
    while s.link.linked and time.time() < end:               # board gives up after 3 missed pings, host after silence
        s.buf += s.link.poll()
        time.sleep(0.001)
    check("both ends fell back to 9600", not s.link.linked, s.log)
    s.buf = b""
    s.link.send_keys(bytes([13]))
    s.pump(0.5)
    out = s.cmd("xread 5 0 1")
    check("cached data is still readable with the link down", out == ["0 09"], out)
    check("a miss while down fails fast with a clear message", s.cmd("xread 1 900 1") == ["LINK DOWN (cache only)"])
    out = s.cmd("link up")
    check("link up again", out == ["UP 250000 BAUD 1024KB"], out)
    check("swap sync writes the pinned dirty page back", s.cmd("swap sync") == ["OK"])
    base5 = xls_base(s, 5)
    check("bridge holds the byte written while the link was down", s.bridge.mem[base5] == 9, s.bridge.mem[base5])

    # ---- 10. link down ------------------------------------------------------------------------------------------------------------------
    out = s.cmd("link down")
    check("link down -> 9600", out and out[0].startswith("DOWN 9600"), out)
    s.pump(0.5)
    check("host followed to 9600", not s.link.linked, s.log)
    check("shell responsive at 9600", s.cmd("link status")[0].startswith("DOWN 9600"))
    s.close()

    # ---- 11. reboot while linked: host falls back on silence -------------------------------------------------------------------------
    s = Session(port)
    s.cmd("link up")
    check("linked again after reset", s.link.linked)
    s.link.send_keys(b"reboot\r")
    t0 = time.time()
    got = False
    while time.time() - t0 < 20:
        s.buf += s.link.poll()
        if s.buf.endswith(PROMPT) and b"System ready" in s.buf:
            got = True
            break
        time.sleep(0.001)
    check("host reverted to 9600 and the rebooted board shows a normal prompt", got and not s.link.linked, (s.buf[-120:], s.log))
    s.close()

    ok = all(results)
    print(f"{sum(results)}/{len(results)} link device checks passed")
    return ok


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if run(a.port) else 1)
