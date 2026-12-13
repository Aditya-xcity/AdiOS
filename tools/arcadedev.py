"""Device tests for the arcade profile (phase 10): native Dino Run and the eight LCD animations.

    python tools/arcadedev.py [--port COM11]

Needs:  python tools/upload.py --arcade
Serial-level evidence only (the LCD cannot be read back): the shell keeps working while an animation runs, a game takes the keyboard and
Esc / Ctrl+C give it back, LCD ownership refuses a second owner, task callbacks stay under the 20 ms limit, and repeated launches leak
no pool block and do not eat the stack. How it LOOKS on the glass has to be judged by a person (docs/PENDING_PHYSICAL.md).
"""
import argparse
import random
import re
import sys
import time

from _common import DEFAULT_PORT
from fuzzdev import Board

sys.stdout.reconfigure(errors="replace")
results = []
NAMES = ["runner", "ball", "loading", "spinner", "walker", "heart", "wave", "logo"]


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(("[PASS] " if cond else "[FAIL] ") + name + ("" if cond else f"  {detail!r}"))


def text(b):
    return b.decode("latin-1").replace("\r", "")


def stat(b, key):
    t = text(b.line("status"))
    m = re.search(key + r": (\d+)", t)
    return int(m.group(1)) if m else None


def memstate(b):
    t = text(b.line("mem"))
    return int(re.search(r"FREE: (\d+) blk", t).group(1)), int(re.search(r"STK MIN: (\d+)B", t).group(1))


def main(port):
    b = Board(port)
    lst = text(b.line("anim list")).split("\n")
    check("anim list shows the eight animations", [l for l in lst if l in NAMES] == NAMES, lst)
    check("anim without a valid name prints usage", "usage" in text(b.line("anim play nosuch")))
    b.ser.close()

    for name in NAMES:                                      # a fresh boot per animation: TASKMAX is a high-water mark
        b = Board(port)
        out = text(b.line(f"anim play {name}"))
        check(f"anim play {name} starts a task", "PID " in out, out)
        b.read(2.5)
        b.buf = b""
        up = text(b.line("uptime"))
        check(f"{name}: the shell still answers while it runs", "UP" in up.upper() or "s" in up, up)
        ps = text(b.line("ps"))
        check(f"{name}: ps lists ANIM", "ANIM" in ps, ps)
        tm = stat(b, "TASKMAX")
        check(f"{name}: longest callback under the 20 ms limit ({tm} us)", tm is not None and tm < 20000, tm)
        stp = text(b.line("anim stop"))
        check(f"{name}: anim stop answers STOPPED", "STOPPED" in stp, stp)
        check(f"{name}: shell fine afterwards", "KERNEL: ok" in text(b.line("status")))
        b.ser.close()

    b = Board(port)
    free0, stk0 = memstate(b)
    b.line("anim play ball")
    check("a second animation is refused while one runs", "STOP IT FIRST" in text(b.line("anim play wave")))
    r = text(b.line("game dino"))
    check("a game is refused while an animation owns the LCD", "PID" not in r and "DINO RUN" not in r, r)
    b.line("anim stop")

    # the game: takes the keyboard, Esc gives it back
    out = text(b.line("game dino mute"))
    check("game dino starts", "DINO RUN" in out, out)
    b.read(1.0)
    b.buf = b""
    b.ser.write(b" ")                                       # title: Space starts
    b.read(0.4)
    for _ in range(6):
        b.ser.write(b" ")                                   # jumps
        b.read(0.5)
    b.buf = b""
    b.ser.write(b"uptime\r")                                # keys belong to the game now: the shell must NOT run this
    b.read(1.0)
    check("while the game runs the keyboard is the game's (no shell output)", "UP" not in text(bytes(b.buf)).upper().replace("UPTIME", ""), b.buf)
    b.buf = b""
    b.ser.write(b"\x1b")
    b.read(1.0)
    check("Esc ends the game with a notice", "GAME ENDED" in text(bytes(b.buf)), b.buf)
    b.buf = b""
    up = text(b.line("uptime"))
    check("shell works after the game", "UP" in up.upper() or "s" in up, up)
    b.line("game dino mute")
    b.read(0.8)
    b.buf = b""
    b.ser.write(b"\x03")
    b.read(1.0)
    check("Ctrl+C also ends the game", "GAME ENDED" in text(bytes(b.buf)), b.buf)

    # repeated launches: no leak, stack intact, no overrun kills
    rng = random.Random(5)
    bad = 0
    stk_min = stk0
    for n in range(40):
        if rng.random() < 0.5:
            b.line(f"anim play {rng.choice(NAMES)}")
            b.read(rng.uniform(0.2, 1.2))
            b.line("anim stop")
        else:
            b.line("game dino mute")
            b.read(rng.uniform(0.3, 0.8))
            for _ in range(rng.randint(0, 5)):
                b.ser.write(rng.choice([b" ", b"\x10", b"\r"]))
                b.read(rng.uniform(0.05, 0.4))
            b.ser.write(rng.choice([b"\x1b", b"\x03"]))
            b.read(0.8)
            b.buf = b""
        free, stk = memstate(b)
        stk_min = min(stk_min, stk)
        if free != free0 or stk < 250:
            bad += 1
            print(f"  launch {n}: free {free} (was {free0}), stack min {stk}")
    check(f"40 mixed launches: no pool leak, stack min {stk_min} B stays above 250", bad == 0, bad)
    tm = stat(b, "TASKMAX")
    check(f"no callback reached the 20 ms limit across all launches ({tm} us)", tm is not None and tm < 20000, tm)
    print(f"\n{sum(results)}/{len(results)} arcade device checks passed")
    b.ser.close()
    return all(results)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    sys.exit(0 if main(ap.parse_args().port) else 1)
