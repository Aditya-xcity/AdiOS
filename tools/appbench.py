"""Measures CPU applications on the real board: frames per second, instructions per second, page-cache hits and misses, key -> LCD latency.

    python tools/appbench.py [--port PORT] [--seconds 20] [snake pong guess ...]

Needs the measurement build:  python tools/upload.py --cpu --gfx --appstats
The program runs as a task for the given time while the PC presses keys at a human-like pace; Esc then makes the firmware print its counters:
    I <instructions> F <flushes = frames> T <ms>      /      H <cache hits> M <misses> L <key samples> <sum of ms> <max ms>
"""
import argparse
import re
import sys
import time

from _common import DEFAULT_PORT, ROOT, require_port
from asm import assemble, image
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
KEYS = {"snake": [0x10, 0x0D, 0x06, 0x0D, 0x0E, 0x0D, 0x02, 0x0D], "pong": [0x10, 0x0E], "guess": [0x10, 0x06, 0x0E, 0x02, 0x0D]}


def bench(s, name, secs):
    mem, _ = assemble((ROOT / "programs" / "cpu" / f"{name}.s").read_text(), 0x0100)
    org, data = image(mem)
    s.bridge.load_image(org, data)
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.0)
    keys, t0, i = KEYS.get(name, [0x10]), time.monotonic(), 0
    while time.monotonic() - t0 < secs:
        s.link.send_keys(bytes([keys[i % len(keys)]]))
        i += 1
        s.pump(0.45)
    s.buf = b""
    s.link.send_keys(bytes([0x1B]))
    s.pump(1.5)
    txt = s.buf.decode("ascii", "replace").replace("\r", "")
    a = re.search(r"I (\d+) F (\d+) T (\d+)", txt)
    b = re.search(r"H (\d+) M (\d+) L (\d+) (\d+) (\d+)", txt)
    if not (a and b):
        print(f"{name}: no counters in the output: {txt[-200:]!r}")
        return None
    ins, fl, ms = map(int, a.groups())
    hit, miss, ln, lsum, lmax = map(int, b.groups())
    r = dict(name=name, fps=fl / (ms / 1000), ips=ins / (ms / 1000), hit=100.0 * hit / max(1, hit + miss), miss_s=miss / (ms / 1000),
             instr_per_frame=ins / max(1, fl), lat_avg=lsum / max(1, ln), lat_max=lmax, keys=ln, seconds=ms / 1000)
    print(f"{name:6} {r['seconds']:.1f} s  {r['fps']:.1f} frames/s  {r['ips']:.0f} instr/s  {r['instr_per_frame']:.0f} instr/frame  "
          f"cache hit {r['hit']:.1f}%  {r['miss_s']:.0f} misses/s  key->LCD latency avg {r['lat_avg']:.0f} ms max {r['lat_max']} ms ({ln} keys)")
    return r


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--seconds", type=float, default=20)
    ap.add_argument("names", nargs="*", default=["snake", "pong", "guess"])
    a = ap.parse_args()
    a.port = require_port(a.port)
    s = Session(a.port)
    s.bridge.load_image(0, bytes(65536))
    for attempt in range(4):
        r = s.cmd("link up")
        if r and r[0].startswith("UP 250000"):
            break
        print("link up attempt", attempt + 1, "->", r)
    else:
        sys.exit("link up failed")
    for n in a.names:
        bench(s, n, a.seconds)
        s.cmd("kill all")
    s.close()
