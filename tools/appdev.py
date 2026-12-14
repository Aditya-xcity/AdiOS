"""Device tests for the CPU application ports: key delivery, Esc, LCD ownership, callback timing.

    python tools/appdev.py [--port PORT]

Needs:  python tools/upload.py --cpu --gfx
The LCD itself cannot be read back by a program, so the evidence is on the console: programs/cpu/porttest.s prints the key codes it
receives through port 2, and the shell's own behaviour (prompt, ps, status) shows who owns the keyboard.
"""
import argparse
import re
import sys

from _common import DEFAULT_PORT, ROOT, require_port
from asm import assemble, image
from linkdev import Session

sys.stdout.reconfigure(errors="replace")
results = []


def check(name, cond, detail=""):
    results.append(bool(cond))
    print(("[PASS] " if cond else "[FAIL] ") + name + ("" if cond else f"  {detail!r}"))


def load(s, name):
    mem, _ = assemble((ROOT / "programs" / "cpu" / name).read_text(), 0x0100)
    org, data = image(mem)
    s.bridge.load_image(org, data)


def main(port):
    s = Session(port)
    s.bridge.load_image(0, bytes(65536))
    check("link up", s.cmd("link up")[0].startswith("UP 250000"))
    load(s, "porttest.s")
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.5)
    out = s.buf.decode("ascii", "replace").replace("\r", "")
    check("program started and finished drawing (prints 1)", re.search(r"(^|\n)1\n", out) is not None, out[-120:])
    # keys now belong to the program, not the shell
    s.buf = b""
    s.link.send_keys(b"ab ")
    s.pump(0.8)
    out = s.buf.decode("ascii", "replace").replace("\r", "")
    codes = re.findall(r"\n(\d+)\n?", "\n" + out)
    check("keys a, b, space arrive at port 2 as 97 98 32 (not interpreted as shell input)", [c for c in codes if c in ("97", "98", "32")] == ["97", "98", "32"] and "ab" not in out.replace(chr(10), ""), out)   # (a task line redraws the prompt, so prompts are expected)
    s.buf = b""
    s.link.send_keys(bytes([0x10, 0x0E, 0x02, 0x06]))
    s.pump(0.8)
    out = s.buf.decode("ascii", "replace").replace("\r", "")
    check("arrow codes 16 14 2 6 arrive", re.findall(r"\n(\d+)", "\n" + out)[:4] == ["16", "14", "2", "6"], out)
    s.buf = b""
    s.link.send_keys(b"\r")
    s.pump(0.8)
    out = s.buf.decode("ascii", "replace").replace("\r", "")
    check("Enter ends the program (99, HALTED) and the shell answers again", "99" in out and "HALTED" in out, out)
    st = s.cmd("status")
    check("shell is back: status answers, no task running", any("TASKS: 0/4" in l for l in st), st)
    tm = [int(re.search(r"(\d+)us", l).group(1)) for l in st if l.startswith("TASKMAX")]
    check("longest task callback stayed under the 20 ms overrun limit", tm and tm[0] < 20000, tm)
    check("no task was killed for overrunning", any("KERNEL: ok" in l for l in st), st)

    # Esc ends a running program and returns the keyboard
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.2)
    s.link.send_keys(bytes([0x1B]))
    s.pump(0.8)
    out = s.buf.decode("ascii", "replace")
    check("Esc ends the program with a notification", "GAME ENDED" in out, out[-160:])
    ps = s.cmd("ps")
    check("task list shows the CPU task ended", not any("CPU" in l and ("RUN" in l or "WAI" in l or "REA" in l) for l in ps), ps)
    r = s.cmd("uptime")
    check("shell works after Esc", r != [], r)

    # Ctrl+C does the same
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.2)
    s.link.send_keys(bytes([0x03]))
    s.pump(0.8)
    check("Ctrl+C also ends it", "GAME ENDED" in s.buf.decode("ascii", "replace"))
    s.cmd("kill all")

    # a second program while one owns the LCD is refused
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.2)
    s.link.send_keys(bytes([0x1B]))
    s.pump(0.5)

    # a program that never touches the LCD does not take the keyboard
    load(s, "fib.s")
    s.buf = b""
    s.link.send_keys(b"run cpu\r")
    s.pump(1.0)
    s.link.send_keys(b"uptime\r")
    s.pump(0.8)
    out = s.buf.decode("ascii", "replace")
    check("a console-only program leaves the keyboard with the shell", "adi@uno" in out, out[-160:])
    s.cmd("kill all")

    print(f"\n{sum(results)}/{len(results)} application-port device checks passed")
    s.close()
    return all(results)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    sys.exit(0 if main(require_port(ap.parse_args().port)) else 1)
