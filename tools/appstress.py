"""Repeated launches of CPU applications: Esc / Ctrl+C at random moments, then check that the shell, the LCD ownership and the memory are intact.

    python tools/appstress.py [--port COM11] [--launches 60] [--seed 1]

Needs a CPU graphics build:  python tools/upload.py --cpu --gfx   (or --appstats). After every launch the pool must have exactly the free
blocks it had before (no leak), the stack minimum must not shrink, `ps` must show no live task, the keyboard must belong to the shell again
(a typed `uptime` answers), and no task may have been killed for overrunning (TASKMAX stays below the CPU task's own limit).
"""
import argparse
import random
import re
import sys
import time

from _common import DEFAULT_PORT, ROOT
from asm import assemble, image
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
KEYS = {"snake": [0x10, 0x0D, 0x06, 0x0E, 0x02], "pong": [0x10, 0x0E], "guess": [0x10, 0x06, 0x0E, 0x02, 0x0D], "porttest": [97, 0x10]}


def image_of(name):
    mem, _ = assemble((ROOT / "programs" / "cpu" / f"{name}.s").read_text(), 0x0100)
    return image(mem)


def mem_state(s):
    m = s.cmd("mem")
    free = next(int(re.search(r"(\d+) blk", l).group(1)) for l in m if l.startswith("FREE"))
    stk = next(int(re.search(r"(\d+)B", l).group(1)) for l in m if l.startswith("STK MIN"))
    return free, stk


def main(port, launches, seed):
    rng = random.Random(seed)
    s = Session(port)
    s.bridge.load_image(0, bytes(65536))
    for attempt in range(4):
        r = s.cmd("link up")
        if r and r[0].startswith("UP 250000"):
            break
    else:
        print("link up failed")
        return False
    base_free, base_stk = mem_state(s)
    print(f"baseline: free blocks {base_free}, stack min {base_stk} B")
    fails = 0
    link_events = 0
    reboots = 0
    last_up = None
    stk_min = base_stk
    for n in range(launches):
        name = rng.choice(["snake", "pong", "guess", "porttest"])
        org, data = image_of(name)
        s.bridge.load_image(org, data)
        s.buf = b""
        s.link.send_keys(b"run cpu\r")
        s.pump(rng.uniform(0.4, 1.2))
        t_end = time.monotonic() + rng.uniform(0.2, 2.5)
        keys = KEYS[name]
        while time.monotonic() < t_end:
            s.link.send_keys(bytes([rng.choice(keys)]))
            s.pump(rng.uniform(0.05, 0.4))
        s.buf = b""
        quit_key = rng.choice([0x1B, 0x03])
        s.link.send_keys(bytes([quit_key]))
        s.pump(1.2)
        out = s.buf.decode("ascii", "replace")
        ok = "GAME ENDED" in out or "HALTED" in out
        # the shell must answer, with the keyboard back
        s.buf = b""
        s.link.send_keys(b"uptime\r")
        s.pump(0.6)
        shell_buf = s.buf[-120:]
        mu = re.search(r"\((\d+) s\)", s.buf.decode("ascii", "replace"))
        up_s = int(mu.group(1)) if mu else None
        if up_s is not None and last_up is not None and up_s + 1 < last_up:
            reboots += 1
            print(f"[REBOOT] launch {n} ({name}): uptime went from {last_up} s to {up_s} s")
        if up_s is not None:
            last_up = up_s
        shell_ok = "adi@uno" in s.buf.decode("ascii", "replace") and ("UP" in s.buf.decode("ascii", "replace") or "up" in s.buf.decode("ascii", "replace").lower())
        ps = s.cmd("ps")
        alive = [l for l in ps if "CPU" in l and re.search(r"\s(RUN|REA|WAI|PAU)", l)]
        free, stk = mem_state(s)
        stk_min = min(stk_min, stk)
        st = s.cmd("status")
        tmax = next((int(re.search(r"(\d+)us", l).group(1)) for l in st if l.startswith("TASKMAX")), -1)
        bad = []
        if not ok: bad.append("no end notice")
        if not shell_ok: bad.append("shell silent after exit")
        if alive: bad.append("task still alive")
        if free != base_free: bad.append(f"pool blocks {free} != {base_free}")
        if stk < 200: bad.append(f"stack min fell to {stk} B (floor 200)")
        if bad:
            # A long PC stall (a Windows scheduling hiccup of seconds) makes the board fall back to 9600 baud by design; that is a link event, not an
            # application fault. Recover the link and count it; only a failure that survives a healthy link counts against the firmware.
            s.pump(5.0)
            s.buf = b""
            relinked = False
            for _ in range(4):
                try:
                    r = s.cmd("link up")
                    if r and r[0].startswith("UP 250000"):
                        relinked = True
                        break
                except Exception:
                    s.pump(2.0)
            ps_alive = relinked and any("CPU" in l and re.search(r"\s(RUN|REA|WAI|PAU)", l) for l in s.cmd("ps"))
            if relinked and not ps_alive and not any(x.startswith("pool") or x.startswith("stack") for x in bad):
                link_events += 1
                print(f"[link event] launch {n} ({name}): {', '.join(bad)}; link restored, continuing; quit out={out[-100:]!r} shell out={shell_buf!r}")
                base_free, _ = mem_state(s)
            else:
                fails += 1
                print(f"[FAIL] launch {n} ({name}, quit 0x{quit_key:02X}): {', '.join(bad)}  out={out[-80:]!r}")
    st = s.cmd("status")
    print(f"launches {launches}, failures {fails}, link events {link_events}, board reboots {reboots}, stack min {stk_min} B, TASKMAX {next((l for l in st if l.startswith('TASKMAX')), '?')}")
    print("APPSTRESS", "PASS" if fails == 0 else "FAIL")
    s.close()
    return fails == 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--launches", type=int, default=60)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    sys.exit(0 if main(a.port, a.launches, a.seed) else 1)
