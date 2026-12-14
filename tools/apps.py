"""Launcher for AdiCPU-8 applications (games): assemble a program and start the terminal bridge with it loaded.

    python tools/apps.py list
    python tools/apps.py run snake [--port PORT]

Needs the CPU graphics firmware profile on the board:  python tools/upload.py --cpu --gfx
Then, in the terminal that opens:  link up   then   run cpu     (arrows / Space / Enter play, Esc quits)
The PC only stores the program bytes (the bridge memory) and forwards keystrokes; the Arduino executes every instruction.
"""
import argparse
import subprocess
import sys

from _common import DEFAULT_PORT, ROOT, require_port
from asm import assemble, image

APPS = {
    "snake": "Snake on a 16x4 logical grid (arrow keys)",
    "pong": "Pong against the Arduino (Up/Down)",
    "guess": "Number guessing (Up/Down +-1, Left/Right +-10, Enter)",
    "hello": "text demo (prints to the console, no LCD)",
    "fib": "Fibonacci numbers (console)",
}


def build(name):
    src = ROOT / "programs" / "cpu" / f"{name}.s"
    if not src.exists():
        sys.exit(f"no such program: {name}")
    mem, _ = assemble(src.read_text(), 0x0100)
    org, data = image(mem)
    out = ROOT / "build" / "apps"
    out.mkdir(parents=True, exist_ok=True)
    path = out / f"{name}.bin"
    path.write_bytes(data)
    return path, org, len(data)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("action", choices=["list", "run"])
    ap.add_argument("name", nargs="?")
    ap.add_argument("--port", default=DEFAULT_PORT)
    a = ap.parse_args()
    if a.action == "list":
        for n, d in APPS.items():
            print(f"{n:8} {d}")
        sys.exit(0)
    if not a.name:
        sys.exit("usage: apps.py run NAME")
    a.port = require_port(a.port)
    path, org, n = build(a.name)
    print(f"{a.name}: {n} bytes at 0x{org:04X}; starting the bridge (Ctrl+] exits). On the board: link up, then run cpu")
    sys.exit(subprocess.call([sys.executable, str(ROOT / "tools" / "terminal.py"), "--port", a.port, "--ram64k",
                              "--image", f"{path}@0x{org:04X}"]))
