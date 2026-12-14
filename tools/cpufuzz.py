"""Garbage-program fuzzer for AdiCPU-8 on the real board.

    python tools/cpufuzz.py [--port PORT] [--rounds 40] [--seed 1]

Needs:  python tools/upload.py --cpu
Each round fills the bridge's 64 KB memory with random bytes (sometimes sprinkled with valid opcodes, sometimes with
every byte a valid opcode), starts `run cpu`, lets it run for a moment, and then requires: the shell still answers,
`kill all` works, the CPU ends in one of its defined states (HALTED / BAD OPCODE / MEM FAULT) or is still running and
killable, and the board never rebooted (the watchdog would show as the boot banner). Also checks that a program that
loops forever does not stop the shell, the LCD task or other tasks (a COUNT task keeps counting).
"""
import argparse
import random
import re
import sys

from _common import DEFAULT_PORT, require_port
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
VALID = [0x00, 0x10, 0x11, 0x12, 0x14, 0x15, 0x16, 0x20, 0x21, 0x22, 0x23, 0x30, 0x31, 0x32, 0x33, 0x40, 0x41, 0x44, 0x48, 0x4C, 0x50,
         0x54, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x60, 0x64, 0x70, 0x71, 0x72, 0x73, 0x74, 0x78, 0x79, 0x7A, 0x7E, 0x90, 0x91, 0xA0, 0xA1]


def main(port, rounds, seed):
    rng = random.Random(seed)
    s = Session(port)
    s.bridge.load_image(0, bytes(65536))
    assert s.cmd("link up")[0].startswith("UP 250000")
    fails = 0
    ended = {}
    for r in range(rounds):
        mode = rng.choice(["random", "opcodes", "mixed"])
        if mode == "random":
            img = bytes(rng.randrange(256) for _ in range(65536 if r % 8 == 0 else 512))
        elif mode == "opcodes":
            img = bytes(rng.choice(VALID) if rng.random() < 0.8 else rng.randrange(256) for _ in range(512))
        else:
            img = bytes(rng.choice(VALID) if rng.random() < 0.4 else rng.randrange(256) for _ in range(512))
        s.bridge.load_image(0x100, img[:65536 - 0x100])
        s.buf = b""
        s.link.send_keys(b"run cpu 256\r")
        s.pump(rng.choice([0.3, 0.8, 1.5]))
        if b"AdiOS BIOS" in s.buf:
            print(f"[FAIL] round {r}: board rebooted ({mode})")
            fails += 1
            break
        txt = s.buf.decode("ascii", "replace")
        for key in ("HALTED", "BAD OP", "MEM FAULT"):
            if key in txt:
                ended[key] = ended.get(key, 0) + 1
        try:
            s.buf = b""
            s.link.send_keys(b"kill all\r")
            s.wait_prompt(8)
            ps = s.cmd("ps")
            if any("CPU" in l and "RUN" in l for l in ps):
                print(f"[FAIL] round {r}: CPU task still alive after kill all")
                fails += 1
        except TimeoutError as e:
            print(f"[FAIL] round {r}: shell not responding after a {mode} program: {e}")
            fails += 1
            break
        if r % 10 == 9:
            m = s.cmd("mem")
            print(f"round {r + 1}/{rounds} fails {fails} ended {ended} {[l for l in m if 'STK MIN' in l]}")

    # an endless program must not block other tasks: a COUNT task keeps counting beside it
    spin = bytes([0x70, 0x00, 0x01])                       # JMP 0x0100
    s.bridge.load_image(0x100, spin)
    s.cmd("run count 100")
    s.link.send_keys(b"run cpu 256\r"); s.pump(0.5)
    a = s.cmd("ps"); s.pump(1.0); b = s.cmd("ps")
    na = [int(re.search(r"n=(\d+)", l).group(1)) for l in a if "COUNT" in l]
    nb = [int(re.search(r"n=(\d+)", l).group(1)) for l in b if "COUNT" in l]
    ok = bool(na and nb) and nb[0] - na[0] >= 7
    print("endless CPU program beside a 100 ms COUNT task: count advanced", (nb[0] - na[0]) if na and nb else None, "in ~1 s (>=7 expected)")
    if not ok:
        fails += 1
    s.cmd("kill all")
    print("CPUFUZZ", "PASS" if fails == 0 else "FAIL", f"({rounds} rounds, ended states {ended})")
    s.close()
    return fails == 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--rounds", type=int, default=40)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if main(a.port, a.rounds, a.seed) else 1)
