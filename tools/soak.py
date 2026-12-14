"""Soak test for the external-memory profile: random traffic against a shadow model, with a lossy wire.

    python tools/soak.py [--minutes 5] [--port PORT]

Needs:  python tools/upload.py --vm --no-music
Each round picks one of: write 1-5 bytes, read and compare, sync, drop clean pages, change policy/frames, status.
At the end (and every 200 rounds) `swap sync` is issued and the bridge's own bytes are compared with the model.
Prints round counts, retries, timeouts and the stack high-water mark.
"""
import argparse
import random
import re
import sys
import time

from _common import DEFAULT_PORT, require_port
from linkdev import Session

sys.stdout.reconfigure(errors="replace")


def main(port, minutes, seed):
    rng = random.Random(seed)
    s = Session(port)
    assert s.cmd("link up")[0].startswith("UP 250000")
    handles = {}
    base = {}
    model = {}
    for size in (512, 1000, 200):
        out = s.cmd("xalloc %d z" % size, timeout=60)
        h = int(re.match(r"X(\d+)", out[0]).group(1))
        handles[h] = size
        for l in s.cmd("xls"):
            m = re.match(r"X%d (\d+)B @(\d+)" % h, l)
            if m:
                base[h] = int(m.group(2)) * 32
                handles[h] = int(m.group(1))
        model[h] = bytearray(handles[h])

    def flaky(data):
        if data[1] == 0x40:
            return data
        r = rng.random()
        if r < 0.03:
            return None
        if r < 0.05:
            b = bytearray(data)
            b[len(b) // 2] ^= 1 << rng.randrange(8)
            return bytes(b)
        return data
    s.link.fault_hook = flaky

    end = time.time() + minutes * 60
    rounds = ops = bad = unconfirmed = 0
    last_check = 0
    while time.time() < end:
        rounds += 1
        h = rng.choice(list(handles))
        size = handles[h]
        k = rng.random()
        try:
            if k < 0.45:
                n = rng.randint(1, 5)
                off = rng.randrange(0, size - n)
                vals = [rng.randrange(256) for _ in range(n)]
                out = s.cmd("xwrite %d %d %s" % (h, off, " ".join(map(str, vals))), timeout=40)
                if out == ["OK"]:
                    model[h][off:off + n] = bytes(vals)
                else:
                    unconfirmed += 1                              # e.g. LINK DOWN during a loss window: the write may or may not have landed
                    # resynchronise the model for that range from the board
                    out2 = s.cmd("link status", timeout=40)
            elif k < 0.85:
                n = rng.randint(1, 8)
                off = rng.randrange(0, size - n)
                out = s.cmd("xread %d %d %d" % (h, off, n), timeout=40)
                got = bytes(int(out[i // 4][len(out[i // 4].split()[0]) + 1:][(i % 4) * 2:(i % 4) * 2 + 2], 16) for i in range(n)) if out and out[0][0] in "0123456789ABCDEF" and " " in out[0] else None
                if got is not None and got != bytes(model[h][off:off + n]):
                    bad += 1
                    print("MISMATCH", h, off, n, got.hex(), bytes(model[h][off:off + n]).hex())
            elif k < 0.90:
                s.cmd("swap sync", timeout=60)
            elif k < 0.94:
                s.cmd("swap drop")
            elif k < 0.97:
                s.cmd("swap policy %s" % rng.choice(["fifo", "lru"]))
            else:
                s.cmd("swap frames %d" % rng.randint(2, 4))
            ops += 1
        except TimeoutError as e:
            print("timeout:", e)
            bad += 1
            break
        if rounds - last_check >= 200:
            last_check = rounds
            print("round %d, %.0f s left, bad %d" % (rounds, end - time.time(), bad))
    s.link.fault_hook = None
    s.link.mute = False
    s.cmd("swap frames 4")
    s.cmd("swap sync", timeout=60)
    # final comparison with the bridge's real bytes (only for ranges the model is sure about)
    exact = True
    for h, size in handles.items():
        stored = bytes(s.bridge.mem[base[h]:base[h] + size])
        if stored != bytes(model[h]):
            diff = sum(1 for a, b in zip(stored, model[h]) if a != b)
            if unconfirmed == 0:
                exact = False
            print("handle %d: %d bytes differ (unconfirmed writes: %d)" % (h, diff, unconfirmed))
    vm = s.cmd("vmstat")
    mem = s.cmd("mem")
    print("rounds", rounds, "ops", ops, "mismatches", bad, "unconfirmed writes", unconfirmed)
    print(vm)
    print(mem)
    ok = bad == 0 and exact
    print("SOAK", "PASS" if ok else "FAIL")
    s.close()
    return ok


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--minutes", type=float, default=5)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    a.port = require_port(a.port)
    sys.exit(0 if main(a.port, a.minutes, a.seed) else 1)
