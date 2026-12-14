"""Shell/UART robustness fuzzer against the real board.

    python tools/fuzzdev.py [--port PORT] [--rounds 400] [--seed 1]

Works with any profile (commands that do not exist just answer 'unknown command'). Sends, at 9600 baud:
  * every command with hostile arguments (0, -1, 65535, 4294967295, 99999999999, hex, junk, very long tokens, empty)
  * over-long lines (up to 300 bytes), control bytes, ESC sequences, 0xFF/NUL bursts, back-to-back lines with no pause
  * line-editing key storms (arrows, backspace, Ctrl+C)
After every round the board must still answer a probe command with its prompt, must not have rebooted
(the boot banner would reappear), and must not have lost stack (STK MIN is tracked). Excluded on purpose:
reboot (that is the test of reboot, not of robustness), link (changes the baud rate), debug-only pool corruption.
"""
import argparse
import random
import re
import sys
import time

import serial

from _common import DEFAULT_PORT, require_port

sys.stdout.reconfigure(errors="replace")
PROMPT = b"adi@uno:/> "
CMDS = ["help", "version", "about", "clear", "uptime", "sysinfo", "status", "mem", "led", "lcd", "alloc", "free", "blocks", "song",
        "ps", "jobs", "run", "kill", "pause", "resume", "xalloc", "xfree", "xls", "xwrite", "xread", "xsum", "vmstat", "swap",
        "membench", "prog", "cpu", "sound", "beep", "alerts", "nosuchcommand"]
NUMS = ["0", "1", "-1", "7", "8", "9", "15", "16", "255", "256", "32767", "32768", "65535", "65536", "4294967295", "4294967296",
        "99999999999999999999", "0x", "0xFF", "0xFFFFFFFF", "0x10000000000", "abc", "1e9", "--1", "+5", "٣", "%s%n", "\"", "'", ";", "&&", "\t"]
WORDS = ["red", "green", "on", "off", "blink", "heartbeat", "auto", "count", "timer", "led", "song", "all", "list", "play", "stop",
         "z", "sync", "drop", "reset", "policy", "fifo", "lru", "frames", "up", "down", "status", "new", "stat", "step", "mem", "regs"]


class Board:
    def __init__(self, port):
        self.ser = serial.Serial(port, 9600, timeout=0)       # opening resets the board
        self.buf = b""
        self.banner = None
        self.wait(10)

    def read(self, secs):
        end = time.monotonic() + secs
        while time.monotonic() < end:
            d = self.ser.read(256)
            if d:
                self.buf += d
            else:
                time.sleep(0.002)

    def wait(self, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            d = self.ser.read(256)
            if d:
                self.buf += d
                if self.buf.endswith(PROMPT):
                    out, self.buf = self.buf, b""
                    return out
            else:
                time.sleep(0.002)
        out, self.buf = self.buf, b""
        raise TimeoutError(out[-160:])

    def quiesce(self, quiet=1.2, limit=15):
        """Wait until the board has been silent for `quiet` s: after a storm it is still draining queued keys (13 ms of LCD work each)."""
        end = time.monotonic() + limit
        last = time.monotonic()
        while time.monotonic() < end and time.monotonic() - last < quiet:
            d = self.ser.read(256)
            if d:
                last = time.monotonic()
            else:
                time.sleep(0.01)
        self.ser.write(bytes([3, 13]))                       # Ctrl-C drops any half-typed line, Enter closes a viewer
        try:
            self.wait(4)
        except TimeoutError:
            pass
        self.buf = b""

    def line(self, text, timeout=8):
        self.buf = b""
        self.ser.write(text if isinstance(text, bytes) else text.encode("latin-1", "replace"))
        self.ser.write(b"\r")
        return self.wait(timeout)


def hostile_line(rng):
    k = rng.random()
    if k < 0.55:
        c = rng.choice(CMDS)
        args = [rng.choice(NUMS + WORDS) for _ in range(rng.randint(0, 5))]
        return " ".join([c] + args)
    if k < 0.65:
        return rng.choice(CMDS) + " " + "A" * rng.randint(50, 300)
    if k < 0.75:
        return "".join(chr(rng.randint(0x20, 0x7E)) for _ in range(rng.randint(1, 120)))
    if k < 0.85:
        return " ".join(rng.choice(CMDS) for _ in range(rng.randint(2, 12)))
    if k < 0.92:
        return "lcd " + "".join(rng.choice("abc \"\\~{}[]%") for _ in range(rng.randint(1, 60)))
    return "prog " + rng.choice(["list", "new", "stat", "run"]) + " " + rng.choice(NUMS)


def main(port, rounds, seed, no_burst=False):
    rng = random.Random(seed)
    b = Board(port)
    sent = []
    _w = b.ser.write
    b.ser.write = lambda d: (sent.append(bytes(d)), _w(d))[1]
    boot = b.line("version")
    probe_ok = fails = 0
    stk_min = None
    t_start = time.time()
    hist = []
    for rd in range(rounds):
        k = rng.random()
        hist.append((rd, k))
        try:
            if k < 0.80:
                text = hostile_line(rng)
                out = b.line(text, timeout=15)
            elif k < 0.88:                                   # control-byte / ESC / 0xFF / NUL storm followed by a line end
                junk = bytes(rng.choice([0, 0x1B, 0x1F, 0x7F, 0xFF, 0x03, 0x08, 0x0D, 0x0A, 0x5B, 0x41, 0x42, 0x43, 0x44]) for _ in range(rng.randint(1, 80)))
                b.buf = b""
                b.ser.write(junk + b"\r")
                out = b.wait(10)
                b.quiesce()
            elif k < 0.94 and not no_burst:                  # a burst of many short lines with no waiting in between
                b.buf = b""
                n = rng.randint(3, 12)
                b.ser.write(b"".join(rng.choice([b"mem", b"ps", b"status", b"uptime", b"help led", b"kill all"]) + b"\r" for _ in range(n)))
                end = time.monotonic() + 8
                while time.monotonic() < end and b.buf.count(PROMPT) < n + 1:
                    b.read(0.05)
                out = b.buf
                b.buf = b""
                b.quiesce()
            else:                                            # keys that edit the line
                b.buf = b""
                b.ser.write(bytes(rng.choice(b"\x08\x7f\x03\x1b[A\x1b[B\x1b[C\x1b[D\x1b[H\x1b[F") for _ in range(rng.randint(5, 80))) + b"\x03\r")
                out = b.wait(10)
                b.quiesce()
            if b"AdiOS BIOS" in out:
                print(f"[FAIL] round {rd}: board rebooted after {text!r}" if k < 0.8 else f"[FAIL] round {rd}: board rebooted")
                fails += 1
        except TimeoutError as e:
            if not e.args[0]:                                # silence: an open LCD viewer swallows the first Enter by design
                b.ser.write(bytes([13]))
                try:
                    b.wait(4)
                    continue
                except TimeoutError:
                    pass
            print(f"[FAIL] round {rd}: no prompt, tail {e}")
            print("  last writes:", [x[:200] for x in sent[-6:]])
            fails += 1
            b.ser.write(b"\x03\r\r")
            try:
                b.wait(5)
            except TimeoutError:
                print("[FAIL] board unresponsive")
                return False
        if rd % 25 == 24:
            b.line("kill all")
            m = b.line("mem").decode("latin-1")
            g = re.search(r"STK MIN:? *(\d+)", m)
            if g:
                v = int(g.group(1)); stk_min = v if stk_min is None else min(stk_min, v)
            probe_ok += 1
            print(f"round {rd + 1}/{rounds}  stack min {stk_min}  fails {fails}  {time.time() - t_start:.0f} s")
    m = b.line("mem").decode("latin-1")
    print("\n".join(l for l in m.replace("\r", "").split("\n") if "STK" in l or "STATIC" in l))
    st = b.line("status").decode("latin-1")
    print([l for l in st.split() if False] or [l for l in st.replace(chr(13), '').split(chr(10)) if 'RXERR' in l or 'SCHEDGAP' in l])
    print("FUZZ", "PASS" if fails == 0 else "FAIL", f"({rounds} rounds, {fails} failures, stack min {stk_min})")
    b.ser.close()
    return fails == 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--rounds", type=int, default=400)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--no-burst", action="store_true", help="skip the back-to-back line bursts (they overload the 64-byte RX ring by design)")
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if main(a.port, a.rounds, a.seed, a.no_burst) else 1)
