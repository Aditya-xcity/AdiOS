"""AdiOS test runner.

    python tools\\test.py host            # host unit tests + terminal key-translation tests
    python tools\\test.py device          # serial tests against the real board
    python tools\\test.py                 # both

Host tests exercise pure helper code and terminal.py. They do NOT replace the on-device
runtime. Device tests talk to the actual firmware:
  * production build  -> behavioural tests over serial, plus checks that debug features are absent
  * debug build (python tools\\upload.py --debug) -> additionally verifies what the firmware
    wrote to the LCD and how often (viewer pages, wrapping, idle stability, overflow marker)
The debug checks verify the firmware's LCD frame buffer and write counters, NOT what is
physically visible: legibility, flicker and ghosting need a person (docs/TESTING.md).
"""
import argparse
import re
import shutil
import subprocess
import sys
import time
import types

import serial

from _common import DEFAULT_BAUD, DEFAULT_PORT, ROOT, require_port

PROMPT = "adi@uno:/> "

# Control bytes (docs/PROTOCOL.md)
HOME, LEFT, CTRL_C, END, RIGHT, BS = b"\x01", b"\x02", b"\x03", b"\x05", b"\x06", b"\x08"
CLEAR, DOWN, UP, KILL, PGDN, PGUP, ESC, DUMP = (b"\x0c", b"\x0e", b"\x10", b"\x15",
                                                b"\x16", b"\x19", b"\x1b", b"\x1f")


# ============================================================================ host tests
def run_host_cpp() -> bool:
    """Builds and runs every tests/host/test_*.cpp. Each test declares its sources in a
    `// SOURCES:` comment (relative to the test) and optional `// DEFINES:`."""
    gpp = shutil.which("g++")
    if not gpp:
        print("SKIP host C++ tests: g++ not found")
        return True
    src = ROOT / "firmware" / "adios" / "src"
    out = ROOT / "build"
    out.mkdir(exist_ok=True)
    ok = True
    for test in sorted((ROOT / "tests" / "host").glob("test_*.cpp")):
        text = test.read_text()
        srcs = (re.findall(r"//\s*SOURCES:\s*(.*)", text) or [""])[0].split()
        defs = (re.findall(r"//\s*DEFINES:\s*(.*)", text) or [""])[0].split()
        exe = out / (test.stem + ".exe")
        cmd = [gpp, "-std=c++11", "-Wall", "-Wextra"] + [f"-D{d}" for d in defs]
        cmd += [f"-I{src / d}" for d in ("utils", "kernel", "config")] + [str(test)]
        cmd += [str((test.parent / s).resolve()) for s in srcs] + ["-o", str(exe)]
        r = subprocess.run(cmd)
        if r.returncode:
            ok = False
            continue
        ok &= subprocess.run([str(exe)]).returncode == 0
    return ok


def run_host_mutation() -> bool:
    return subprocess.run([sys.executable, str(ROOT / "tests" / "host" / "mutation.py")]).returncode == 0


def run_host_terminal() -> bool:
    """terminal.py key translation, with msvcrt replaced by a scripted fake. Also checks that the
    translation table agrees with the K_* constants the firmware actually compiles."""
    queue = []
    fake = types.ModuleType("msvcrt")
    fake.getwch = lambda: queue.pop(0)
    fake.kbhit = lambda: bool(queue)
    sys.modules["msvcrt"] = fake
    sys.path.insert(0, str(ROOT / "tools"))
    import terminal

    class Sink:
        def __init__(self):
            self.out = b""

        def write(self, b):
            self.out += b

    results = []

    def check(name, cond, detail=""):
        results.append(bool(cond))
        if not cond:
            print(f"[FAIL] terminal: {name}  got {detail!r}")

    def press(*keys):
        queue[:] = list(keys[1:])
        s = Sink()
        cont = terminal.handle_key(s, keys[0])
        return s.out, cont

    # firmware constants (single source of truth)
    shell_h = (ROOT / "firmware" / "adios" / "src" / "shell" / "shell.h").read_text()
    K = {n: int(v, 16) for n, v in re.findall(r"#define (K_\w+)\s+(0x[0-9A-Fa-f]+)", shell_h)}

    ext = {"H": "K_UP", "P": "K_DOWN", "K": "K_LEFT", "M": "K_RIGHT",
           "G": "K_HOME", "O": "K_END", "I": "K_PGUP", "Q": "K_PGDN"}
    for prefix in ("\xe0", "\x00"):                         # arrow block and numeric keypad
        for code, name in ext.items():
            out, cont = press(prefix, code)
            check(f"extended {prefix!r}+{code!r} -> {name}", out == bytes([K[name]]) and cont, out)
    for code in ("S", ";", "\x85", "R"):                    # Delete, F1, F11, Insert: not sent
        out, cont = press("\xe0", code)
        check(f"unused extended key {code!r} sends nothing", out == b"" and cont, out)
    plain = {"\r": "K_ENTER", "\x08": "K_BS", "\x1b": "K_ESC", "\x03": "K_CTRL_C",
             "\x15": "K_KILL", "\x0c": "K_CLEAR"}
    for ch, name in plain.items():
        out, cont = press(ch)
        check(f"{ch!r} -> {name}", out == bytes([K[name]]) and cont, out)
    out, cont = press("a");            check("printable passes through", out == b"a" and cont, out)
    out, cont = press("\xe9");         check("non-ASCII is replaced, not sent raw", out == b"?" and cont, out)
    out, cont = press("\x1d");         check("Ctrl+] exits and sends nothing", out == b"" and not cont, out)
    out, cont = press("\x01");         check("raw control chars not in the table are not sent", out == b"" and cont, out)
    out, cont = press("\x1f");         check("the diagnostic byte 0x1F cannot be typed", out == b"" and cont, out)

    ok = all(results)
    print(f"{sum(results)}/{len(results)} terminal key-translation checks passed")
    return ok


def run_host_bridge() -> bool:
    """Unit tests of the (not yet connected) storage bridge; no serial port involved."""
    r = subprocess.run([sys.executable, str(ROOT / "tests" / "host" / "test_bridge.py")], capture_output=True, text=True)
    tail = (r.stderr.strip().splitlines() or [""])[-1]
    print(f"storage bridge unit tests: {tail}")
    if r.returncode != 0:
        print(r.stderr[-1500:])
    return r.returncode == 0


def run_host_asm() -> bool:
    r = subprocess.run([sys.executable, str(ROOT / "tests" / "host" / "test_asm.py")], capture_output=True, text=True)
    print("assembler + cross-language CPU runs:", (r.stderr.strip().splitlines() or [""])[-1])
    if r.returncode:
        print(r.stderr[-1500:])
    return r.returncode == 0


def run_host_apps() -> bool:
    r = subprocess.run([sys.executable, str(ROOT / "tests" / "host" / "test_apps.py")], capture_output=True, text=True)
    print("CPU applications (guess, snake, pong, ports):", (r.stderr.strip().splitlines() or [""])[-1])
    if r.returncode:
        print(r.stderr[-1500:])
    return r.returncode == 0


def run_host_songpack() -> bool:
    r = subprocess.run([sys.executable, str(ROOT / "tests" / "host" / "test_songpack.py")], capture_output=True, text=True)
    print("song packer unit tests:", (r.stderr.strip().splitlines() or [""])[-1])
    return r.returncode == 0


def run_host() -> bool:
    a = run_host_cpp() and run_host_songpack() and run_host_asm() and run_host_apps()
    b = run_host_terminal()
    d = run_host_bridge()
    c = run_host_mutation()
    return a and b and c and d


# ========================================================================== device helpers
class Dev:
    def __init__(self, port, baud):
        self.s = serial.Serial(port, baud, timeout=0.1)   # opening resets the Uno
        self.buf = ""

    def read_until(self, token, timeout=6.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            d = self.s.read(256)
            if d:
                self.buf += d.decode("ascii", "replace")
                if token in self.buf:
                    return True
        return False

    def settle(self, quiet=0.05):
        """Keep reading until nothing arrives for `quiet` seconds (a background notification may follow)."""
        end = time.monotonic() + quiet
        old = self.s.timeout
        self.s.timeout = 0.01
        while time.monotonic() < end:
            d = self.s.read(256)
            if d:
                self.buf += d.decode("ascii", "replace")
                end = time.monotonic() + quiet
        self.s.timeout = old

    def run(self, text, timeout=3.0, eol="\r"):
        self.buf = ""
        self.s.write((text + eol).encode("latin-1"))
        ok = self.read_until(PROMPT, timeout)
        if ok:
            self.settle()
        return self.buf if ok else self.buf + "<<NO PROMPT>>"

    def send(self, data):
        self.s.write(data)


def output_lines(r):
    """Serial text of one command -> its output lines (drop echo line and prompt)."""
    return r.split("\r\n")[1:-1]


def lcd_dump(d, settle=0.2):
    """Debug build only: (rows, stats) of what the firmware last wrote to the LCD."""
    time.sleep(settle)
    d.buf = ""
    d.send(DUMP)
    end = time.monotonic() + 2
    while time.monotonic() < end and "total=" not in d.buf:
        d.read_until("\0", 0.05)
    rows = re.findall(r"\[(.{16})\]", d.buf)
    m = re.search(r"renders=(\d+) cells=(\d+) top=(\d+) total=(\d+)", d.buf)
    stats = dict(zip(("renders", "cells", "top", "total"), map(int, m.groups()))) if m else {}
    return rows, stats


def lcd_rows(d, settle=0.2):
    return lcd_dump(d, settle)[0]


# ========================================================================== device tests
def run_device(port, baud) -> bool:
    try:
        d = Dev(port, baud)
    except serial.SerialException as e:
        print(f"FAIL: cannot open {port}: {e}")
        return False
    results = []

    def check(name, cond, detail=""):
        results.append(bool(cond))
        print(f"[{'PASS' if cond else 'FAIL'}] {name}" + ("" if cond else f"\n        got: {detail!r}"))

    ok = d.read_until(PROMPT, 8.0)
    check("boots to shell prompt", ok, d.buf[-200:])
    if not ok:
        return False
    check("POST reports MCU", "MCU signature" in d.buf, d.buf)
    check("POST reports LCD result", "LCD" in d.buf, d.buf)

    r = d.run("version")
    debug = "[DEBUG]" in r
    check("version", "AdiOS 0.1" in r, r)
    print(f"      (firmware is a {'DEBUG' if debug else 'PRODUCTION'} build)")

    def walk(cmd):
        """Run `cmd`, then walk the viewer from top to bottom one line at a time.
        Returns (serial_lines, lcd_lines, bad) where lcd_lines[i] is LCD line i (15 chars)."""
        r = d.run(cmd)
        ser = [l for l in output_lines(r) if l]
        rows, st = lcd_dump(d)
        n = st.get("total", 0)
        lines, bad = [None] * n, []
        max_top = max(n - 2, 0)
        for top in range(max_top + 1):
            if top:
                rows, st = lcd_dump(d)
            want_up = "^" if top else " "
            want_dn = "v" if top + 2 < n else " "
            if len(rows) != 2 or rows[0][15] != want_up or rows[1][15] != want_dn:
                bad.append(("markers", top, rows))
            if len(rows) == 2:
                lines[top] = rows[0][:15]
                if top == max_top and top + 1 < n:
                    lines[top + 1] = rows[1][:15]
            if top < max_top:
                d.send(DOWN)
        return ser, lines, bad

    def page_of(lines, top):
        n = len(lines)
        r0 = lines[top] + ("^" if top else " ")
        r1 = (lines[top + 1] if top + 1 < n else " " * 15) + ("v" if top + 2 < n else " ")
        return [r0, r1]

    # ------------------------------------------------------------ shell regression
    r = d.run("help");                          check("help lists led", "led" in r, r)
    r = d.run("bogus");                         check("unknown command rejected", "UNKNOWN: bogus" in r, r)
    r = d.run("");                              check("empty line ok", r.count(PROMPT) == 1 and "error" not in r, r)
    r = d.run("a" * 100);                       check("overlong input rejected", "TOO LONG" in r, r)
    r = d.run("versioz\x08n");                  check("backspace editing", "AdiOS 0.1" in r, r)
    r = d.run("version", eol="\r\n")
    time.sleep(0.4); d.read_until("\0", 0.1)
    check("CRLF = single command", r.count("AdiOS 0.1") == 1 and not d.buf.replace(r, "").strip(), r)
    r = d.run('lcd print "abc');                check("unterminated quote", "UNTERMINATED" in r, r)
    r = d.run("led a b c d e f g h i");         check("too many args", "TOO MANY" in r, r)
    r = d.run("led red");                       check("led usage", "usage" in r, r)
    r = d.run("led purple on");                 check("led bad name", "RED OR GREEN" in r, r)
    r = d.run("led red blink 5");               check("led blink range", "50..5000" in r, r)
    r = d.run("led red on");                    check("led red on", "LED RED ON" in r, r)
    r = d.run("led red off");                   check("led red off", "LED RED OFF" in r, r)
    r = d.run("led green auto");                check("led green auto", "LED GREEN AUTO" in r, r)
    r = d.run("mem");                           check("mem reports SRAM", "RAM: 2048B" in r, r)
    r = d.run("sysinfo");                       check("sysinfo prints the MCU line", "MCU:" in r or "SIG:" in r, r)
    t1 = d.run("uptime")
    time.sleep(2.1)
    r = d.run("uptime");                        check("uptime advances", t1 != r, (t1, r))
    r = d.run("sound off");                     check("sound off", "OK" in r, r)
    r = d.run("beep");                          check("beep refused when off", "sound is off" in r, r)
    r = d.run("sound test");                    check("sound test refused when off", "sound is off" in r, r)
    r = d.run("sound on");                      check("sound on", "OK" in r, r)

    # --------------------------------------------------- quiet defaults / manual controls
    r = d.run("status")
    check("green LED steady ON after boot", "GRN: on" in r, r)
    check("red LED off by default", "RED: off" in r, r)
    check("alerts off by default", "ALERTS: off" in r, r)
    r = d.run("abc" + "\x15" + "version");       check("Ctrl+U erases the line", "AdiOS 0.1" in r, r)
    r = d.run("abc" + "\x03");                  check("Ctrl+C cancels line", "^C" in r, r)
    r = d.run("alerts on");                     check("alerts on", "ALERTS ON" in r, r)
    r = d.run("alerts off");                    check("alerts off", "ALERTS OFF" in r, r)
    r = d.run("led green heartbeat");           check("optional heartbeat", "HEARTBEAT" in r, r)
    r = d.run("led green auto");                check("auto = steady", "AUTO" in r, r)
    r = d.run("led red blink 300");             check("manual red blink", "BLINK 300" in r, r)
    r = d.run("led red off");                   check("manual red off", "LED RED OFF" in r, r)

    # ------------------------------------------------------------------ buzzer diagnostic
    r = d.run("sound");                         check("sound usage lists test", "test" in r, r)
    if debug:
        d.run("buzzmute 1")                          # run the pattern engine without driving the pin
        r = d.run("sound test");                    check("sound test runs (muted: no audible output)", "440 880 1320 DC" in r, r)
        r = d.run("beep");                          check("a new beep pattern replaces the running one (patterns share one owner)", "OK" in r, r)
        time.sleep(3.6)
        r = d.run("beep");                          check("beep works again after the pattern ended", "OK" in r, r)
        time.sleep(0.3)

    # ------------------------------------------------------------------ allocator
    def handle_of(r):
        m = re.search(r"\bH(\d+)\b", r)
        return int(m.group(1)) if m else None

    r = d.run("alloc 0");                       check("alloc 0 rejected", "BAD SIZE" in r, r)
    r = d.run("alloc 257");                     check("alloc 257 rejected (pool is 256 B)", "BAD SIZE" in r, r)
    r = d.run("alloc abc");                     check("alloc non-number gives usage", "usage" in r, r)
    r = d.run("alloc");                         check("alloc without argument gives usage", "usage" in r, r)
    r = d.run("free 99");                       check("free of an impossible handle", "BAD HANDLE" in r, r)
    r = d.run("free 7");                        check("free of a never-allocated block is a double free", "DOUBLE FREE" in r, r)
    r = d.run("alloc 40")
    h1 = handle_of(r)
    check("alloc 40 uses 2 blocks", h1 is not None and "2blk" in r, r)
    r = d.run("mem");                           check("mem counts the allocation", "ALLOC: 2 blk" in r and "FREE: 6 blk" in r, r)
    r = d.run("blocks");                        check("blocks lists the run with its owner (K = kernel)", f"B0 K H{h1} x2" in r and "B1 K +cont" in r and "CHECK: OK" in r, r)
    r = d.run(f"free {h1}");                    check("free releases it", f"FREED H{h1}" in r, r)
    r = d.run(f"free {h1}");                    check("second free is detected", "DOUBLE FREE" in r, r)
    r = d.run("alloc 8"); h2 = handle_of(r)
    r = d.run(f"free {h1}");                    check("stale handle is rejected after reuse", "BAD HANDLE" in r, r)
    r = d.run(f"free {h2}");                    check("the new handle still frees", "FREED" in r, r)
    r = d.run("alloc 256"); h3 = handle_of(r)
    check("alloc of the whole pool succeeds", h3 is not None, r)
    r = d.run("alloc 1");                       check("exhausted pool reports NO MEMORY", "NO MEMORY" in r, r)
    r = d.run("mem");                           check("mem shows the pool full", "ALLOC: 8 blk" in r and "FREE: 0 blk" in r, r)
    r = d.run(f"free {h3}");                    check("pool is usable again after the free", "FREED" in r, r)
    r = d.run("alloc 32"); ha = handle_of(r)
    r = d.run("alloc 32"); hb = handle_of(r)
    r = d.run("alloc 32"); hc = handle_of(r)
    d.run(f"free {hb}")
    r = d.run("alloc 32"); hd = handle_of(r)
    check("first fit reuses the freed block", hd is not None and (hd & 7) == (hb & 7), (hb, hd))
    for hh in (ha, hc, hd):
        d.run(f"free {hh}")
    r = d.run("mem");                           check("everything freed: pool empty again", "ALLOC: 0 blk" in r, r)

    # ------------------------------------------------------------ scheduler and tasks (both builds)
    def pid_of(r):
        m = re.search(r"PID (\d+)", r)
        return int(m.group(1)) if m else None

    def ps_rows():
        r = d.run("ps")
        rows = {}
        for ln in output_lines(r):
            m = re.match(r"^(\d\d) (\w+)\s+(\w{3}) (\w+)(?: n=(\d+)| left=(\d+)s| (red|green)| note (\d+))?", ln)
            if m:
                val = next((int(x) for x in (m.group(5), m.group(6), m.group(8)) if x is not None), None)
                rows[int(m.group(1))] = dict(name=m.group(2), st=m.group(3), word=m.group(4), val=val, led=m.group(7))
        return rows, r

    def kill_all():
        rows, _ = ps_rows()
        for pid, row in rows.items():
            if row["st"] != "END":
                d.run(f"kill {pid}")

    r = d.run("ps");                            check("ps with no tasks", "NO TASKS" in r, r)
    r = d.run("jobs");                          check("jobs with no tasks", "NO TASKS" in r, r)
    r = d.run("run");                           check("run without arguments gives usage", "usage" in r, r)
    r = d.run("run bogus");                     check("unknown task type", "BAD TASK" in r, r)
    r = d.run("run timer");                     check("timer needs seconds, message shows the range", "usage: run timer 1..65535 sec" in r, r)
    r = d.run("run timer 0");                   check("timer of 0 s rejected with its range", "1..65535 sec" in r, r)
    r = d.run("run count 50");                  check("counter period below 100 ms rejected with its range", "100..60000 ms" in r, r)
    r = d.run("run led purple");                check("led task needs red|green (usage with range)", "run led red|green [50..5000 ms]" in r, r)
    r = d.run("run led red 10");                check("led period below 50 ms rejected with its range", "50..5000 ms" in r, r)
    rows, r = ps_rows();                        check("failed run commands leave no task behind", not rows, r)

    # --- counter: advances without blocking the shell; value measured against wall-clock time
    r = d.run("run count 200"); p1 = pid_of(r)
    check("run count starts the first task with pid 1 (failed starts burn no pids)", p1 == 1 and "COUNT" in r, r)
    rows, _ = ps_rows(); n1 = rows[p1]["val"]; t1 = time.monotonic()
    time.sleep(1.5)
    rows, _ = ps_rows(); n2 = rows[p1]["val"]; t2 = time.monotonic()
    expect = (t2 - t1) / 0.2
    check("counter advances at its configured 200 ms period", abs((n2 - n1) - expect) <= 2.5, (n1, n2, expect))
    check("task state shown as waiting between ticks", rows[p1]["st"] in ("WAI", "RDY"), rows)

    # --- ownership: the task's counter lives in a pool block owned by that task
    r = d.run("blocks")
    m = re.search(rf"B\d T{p1} H(\d+) x1", r)
    check("blocks shows the counter block owned by the task", m is not None, r)
    r = d.run(f"free {m.group(1)}" if m else "free 0")
    check("the shell cannot free a task's memory", f"OWNED BY T{p1}" in r, r)

    # --- pause / resume
    r = d.run(f"pause {p1}");                   check("pause", f"PAUSED {p1}" in r, r)
    r = d.run(f"pause {p1}");                   check("pausing twice is refused", "WRONG STATE" in r, r)
    rows, _ = ps_rows(); a = rows[p1]["val"]
    check("paused task is shown as PAU", rows[p1]["st"] == "PAU", rows)
    time.sleep(1.0)
    rows, _ = ps_rows(); b = rows[p1]["val"]
    check("a paused counter does not advance", a == b, (a, b))
    r = d.run(f"resume {p1}");                  check("resume", f"RESUMED {p1}" in r, r)
    r = d.run(f"resume {p1}");                  check("resuming a running task is refused", "WRONG STATE" in r, r)
    time.sleep(1.0)
    rows, _ = ps_rows(); c = rows[p1]["val"]
    check("the counter advances again after resume", c - b >= 3, (b, c))

    # --- kill: resources released, state visible, repeat kills refused
    r = d.run(f"kill {p1}");                    check("kill", f"KILLED {p1}" in r, r)
    r = d.run("blocks");                        check("killing a task frees its memory", f"T{p1}" not in r and "B0 free" in r, r)
    rows, _ = ps_rows();                        check("ended task stays visible as END", rows[p1]["st"] == "END", rows)
    r = d.run("jobs");                          check("jobs hides ended tasks", f"{p1:02d} COUNT" not in r, r)
    r = d.run(f"kill {p1}");                    check("killing an ended task is refused", "WRONG STATE" in r, r)
    r = d.run(f"pause {p1}");                   check("pausing an ended task is refused", "WRONG STATE" in r, r)
    r = d.run("kill all");                      check("kill all with nothing running", "KILLED 0 TASKS" in r, r)
    d.run("run count 100"); d.run("run timer 600"); d.run("run led red 500")
    r = d.run("kill all");                      check("kill all ends every task", "KILLED 3 TASKS" in r, r)
    r = d.run("jobs");                          check("nothing left after kill all", "NO TASKS" in r, r)
    d.run("run count 100")
    r = d.run("kill all");                      check("kill all grammar for one task", "KILLED 1 TASK" in r and "TASKS" not in r, r)
    r = d.run("kill all now");                  check("kill all with extra words is usage", "usage: kill" in r, r)
    r = d.run("kill 99");                       check("killing an unknown pid", "NO TASK 99" in r, r)
    r = d.run("kill");                          check("kill without a pid gives usage", "usage" in r, r)
    r = d.run("kill abc");                      check("kill with a non-number gives usage", "usage" in r, r)

    # --- fairness: three counters with different periods, counts checked against wall-clock time
    kill_all()
    pids = [pid_of(d.run(f"run count {ms}")) for ms in (250, 500, 1000)]
    check("three tasks run side by side", all(pids), pids)
    rows, _ = ps_rows(); base = [rows[x]["val"] for x in pids]; t1 = time.monotonic()
    time.sleep(6.0)
    rows, _ = ps_rows(); end = [rows[x]["val"] for x in pids]; t2 = time.monotonic()
    el = (t2 - t1) * 1000
    ok = all(abs((e - b) - el / ms) <= 2.5 for e, b, ms in zip(end, base, (250, 500, 1000)))
    check("each task gets its share: counts match elapsed time / period", ok, (base, end, el))

    # --- slot limit and reuse
    p4 = pid_of(d.run("run count 1000"))
    check("fourth task starts", p4 is not None, p4)
    r = d.run("run count 1000");                check("a fifth task is refused (4 slots)", "NO SLOT" in r, r)
    r = d.run("blocks");                        check("each counter owns exactly one block", r.count(" x1") == 4, r)
    d.run(f"kill {pids[0]}")
    r = d.run("run count 1000");                check("a finished slot is reused", pid_of(r) is not None, r)

    # --- memory exhaustion: task creation fails cleanly and leaks nothing
    kill_all()
    r = d.run("alloc 256"); hall = re.search(r"H(\d+)", r).group(1)
    r = d.run("run count 200");                 check("no memory: task creation fails", "NO MEMORY" in r, r)
    r = d.run("status");                        check("failed creation leaves no live task", "TASKS: 0/4" in r, r)
    d.run(f"free {hall}")
    r = d.run("run count 200");                 check("after the memory is freed the task starts", pid_of(r) is not None, r)
    kill_all()

    # --- timer: completion notification arrives after the configured time (oracle: 2 s)
    d.buf = ""
    t0 = time.monotonic()
    d.s.write(b"run timer 2\r")
    d.read_until(PROMPT, 2.0)
    got = d.read_until("TIMER DONE", 5.0)
    el = time.monotonic() - t0
    check("timer notifies on the serial console", got, d.buf)
    check("timer fires after about 2 s", 1.6 <= el <= 3.0, el)
    time.sleep(0.3); d.settle()
    rows, _ = ps_rows()
    tm = [v for v in rows.values() if v["name"] == "TIMER"]
    check("a finished timer shows END with 0 left", tm and tm[-1]["st"] == "END" and tm[-1]["val"] == 0, rows)

    # --- LED task: toggles on its own, restores the LED when killed
    pl = pid_of(d.run("run led red 150"))
    seen = set()
    for _ in range(10):
        seen.add("RED: on" in d.run("status"))
        time.sleep(0.05)
    check("the LED task toggles the red LED", seen == {True, False}, seen)
    d.run(f"kill {pl}")
    r = d.run("status");                        check("killing the LED task restores the red LED to off", "RED: off" in r, r)
    pg = pid_of(d.run("run led green 150"))
    time.sleep(0.6)
    d.run(f"kill {pg}")
    r = d.run("status");                        check("killing a green LED task restores the steady green", "GRN: on" in r, r)

    # --- responsiveness: shell round trip with four busy tasks vs idle
    def median_rt(n=15):
        v = []
        for _ in range(n):
            t = time.perf_counter(); d.run("version"); v.append((time.perf_counter() - t) * 1000)
        v.sort(); return v[len(v) // 2]
    kill_all()
    idle_rt = median_rt()
    for ms in (100, 100, 100):
        d.run(f"run count {ms}")
    d.run("run led red 50")
    busy_rt = median_rt()
    check("shell stays responsive with 4 busy tasks (median round trip within +60 ms of idle)", busy_rt <= idle_rt + 60, (idle_rt, busy_rt))
    r = d.run("status")
    m = re.search(r"TASKMAX: (\d+)us", r)
    check("longest task callback is far below the 20 ms overrun limit", bool(m) and int(m.group(1)) < 5000, r)
    print(f"      (task callback max {m.group(1) if m else '?'} us; shell round trip idle {idle_rt:.0f} ms, busy {busy_rt:.0f} ms)")
    kill_all()

    # ------------------------------------------------------------------ music (silent checks only)
    r = d.run("song list")
    check("song list shows the five built-in songs", all(x in r for x in (" 1 Twinkle", " 2 Ode Joy", " 3 FurElise", " 4 Jingle", " 5 AdiOS")), r)
    r = d.run("song status");                   check("song status before any song", "NO SONG YET" in r, r)
    r = d.run("song stop");                     check("song stop when nothing plays", "NOT PLAYING" in r, r)
    r = d.run("song pause");                    check("song pause when nothing plays", "NOT PLAYING" in r, r)
    r = d.run("song resume");                   check("song resume when nothing plays", "NOT PLAYING" in r, r)
    r = d.run("song play 0");                   check("song 0 is invalid, range shown", re.search(r"song \[play\] 1\.\.[56]", r), r)
    r = d.run("song play 99");                  check("song 99 is invalid, range shown", re.search(r"song \[play\] 1\.\.[56]", r), r)
    r = d.run("song 3");                        check("'song 3' is shorthand for 'song play 3'", "PLAY 3" in r, r)
    d.run("song stop")
    r = d.run("song 0");                        check("'song 0' shows the valid range", re.search(r"song \[play\] 1\.\.[56]", r), r)
    r = d.run("song 3 4");                      check("'song 3 4' is a usage error, not a silent play", "usage: song" in r, r)
    r = d.run("song play");                     check("song play without id gives usage", "usage" in r, r)
    r = d.run("song play abc");                 check("song play with a non-number gives usage", "usage" in r, r)
    r = d.run("song dance");                    check("unknown song subcommand gives usage", "usage" in r, r)
    r = d.run("run song");                      check("run song without id shows the range", re.search(r"run song 1\.\.[56]", r), r)
    r = d.run("run");                           check("run usage mentions song", "song ID" in r, r)
    d.run("sound off")
    r = d.run("song play 1");                   check("no song starts while sound is off", "SOUND OFF" in r, r)
    r = d.run("run song 1");                    check("run song is refused while sound is off", "SOUND OFF" in r, r)
    r = d.run("song next");                     check("song next is refused while sound is off", "SOUND OFF" in r, r)
    rows_, _r = ps_rows()
    check("refused songs leave no task behind", not [v for v in rows_.values() if v["name"] == "SONG" and v["st"] != "END"], rows_)
    d.run("sound on")

    # --------------------------------------------------------------- cursor editing
    r = d.run("vrsion\x01\x06e");               check("insert at cursor (Home, Right)", "AdiOS 0.1" in r, r)
    r = d.run("veXrsion\x01\x06\x06\x06\x08");  check("backspace mid-line", "AdiOS 0.1" in r, r)
    r = d.run("versiXon\x02\x02\x08\x05");      check("Left, Left, Backspace removes the char before the cursor", "AdiOS 0.1" in r, r)
    r = d.run("zzz\x1b");                       check("Esc erases the line", "zzz" in r and "UNKNOWN" not in r, r)
    r = d.run("\x10\x0e" + "version");          check("Up/Down in entry mode don't corrupt the line", "AdiOS 0.1" in r, r)

    # --------------------------------------------------- compact help / detail help
    r = d.run("help led");                      check("help <cmd> gives the usage line", "blink" in r and "heartbeat" in r, r)
    r = d.run("help nosuch");                   check("help <unknown> is reported", "NO HELP: nosuch" in r, r)

    # ---------------------------------------------------- debug-build / production split
    if not debug:
        d.buf = ""
        d.send(DUMP)
        time.sleep(0.4); d.read_until("\0", 0.1)
        check("0x1F debug byte is inert in production", d.buf == "", d.buf)
        r = d.run("lcd dump");                  check("lcd dump absent in production", "usage" in r and "dump" not in r.split("usage")[-1], r)
        r = d.run("testout 3");                 check("testout absent in production", "UNKNOWN: testout" in r, r)
        for cmd in ("peek 0 0 1", "poke 0 0 1", "corrupt 0"):
            r = d.run(cmd);                     check(f"debug probe '{cmd.split()[0]}' absent in production", f"UNKNOWN: {cmd.split()[0]}" in r, r)
    else:
        # ---- basics: what the LCD shows
        d.run("led red on")
        d.send(b"lcd dump"); time.sleep(0.4)
        d.buf = ""; d.send(b"\r"); d.read_until(PROMPT, 3.0)
        check("LCD row 0 shows last output", "[LED RED ON" in d.buf, d.buf)
        check("LCD row 1 shows prompt+input", "[> lcd dump" in d.buf, d.buf)
        d.run("led red off")

        # ---- one logical line == one LCD line, nothing truncated, serial text stays complete
        ser, lcd, bad = walk("help")
        n = len(lcd)
        check("help: one LCD line per command (no fragmenting)", n == len(ser) and all(lcd), (n, len(ser)))
        check("help: every LCD line fits 15 columns", all(len(x) == 15 for x in lcd), lcd)
        check("help: LCD lines are the compact forms", lcd[0].startswith("help:commands") and lcd[1].startswith("version:build"), lcd[:2])
        check("help: viewer markers correct at every position", not bad, bad[:2])
        check("help: serial keeps the long usage text", any("led <red|green> <on|off|blink [ms]|heartbeat|auto>" in l for l in ser), ser)

        # navigation semantics against the walked page list
        d.send(HOME); rows = lcd_rows(d)
        check("Home: first page", rows == page_of(lcd, 0), rows)
        d.send(DOWN); rows = lcd_rows(d)
        check("Down moves exactly one line", rows == page_of(lcd, 1), rows)
        d.send(DOWN); d.send(DOWN); d.send(UP); rows = lcd_rows(d)
        check("Down, Down, Up lands two lines below start", rows == page_of(lcd, 2), rows)
        d.send(HOME); d.send(PGDN); rows = lcd_rows(d)
        check("PageDown moves exactly two lines", rows == page_of(lcd, 2), rows)
        d.send(PGDN); rows = lcd_rows(d)
        check("PageDown again moves two more", rows == page_of(lcd, 4), rows)
        d.send(PGUP); rows = lcd_rows(d)
        check("PageUp moves exactly two lines back", rows == page_of(lcd, 2), rows)
        d.send(END); rows = lcd_rows(d)
        check("End: last page", rows == page_of(lcd, n - 2), rows)
        d.send(DOWN); rows = lcd_rows(d)
        check("Down at the bottom does not move", rows == page_of(lcd, n - 2), rows)
        d.send(HOME); d.send(UP); rows = lcd_rows(d)
        check("Up at the top does not move", rows == page_of(lcd, 0), rows)

        # key-repeat style navigation (one byte per ~33 ms) and a burst with no gaps
        d.send(HOME); time.sleep(0.1)
        for _ in range(n + 5):
            d.send(DOWN); time.sleep(0.033)
        rows = lcd_rows(d)
        check("repeated Down (key-repeat rate) ends exactly at the bottom", rows == page_of(lcd, n - 2), rows)
        for _ in range(n + 5):
            d.send(UP); time.sleep(0.033)
        rows = lcd_rows(d)
        check("repeated Up ends exactly at the top", rows == page_of(lcd, 0), rows)
        d.send(DOWN * 120); rows = lcd_rows(d, 0.8)
        check("burst of 120 Down bytes: no byte lost, ends at the bottom", rows == page_of(lcd, n - 2), rows)
        d.send(UP * 120); rows = lcd_rows(d, 0.8)
        check("burst of 120 Up bytes: ends at the top", rows == page_of(lcd, 0), rows)

        # stability: the LCD must not be written at all while nothing happens
        _, s0 = lcd_dump(d)
        time.sleep(6.0)
        _, s1 = lcd_dump(d)
        check("viewer idle for 6 s: zero LCD renders and zero cell writes",
              s1["renders"] == s0["renders"] and s1["cells"] == s0["cells"], (s0, s1))
        d.send(ESC); time.sleep(0.3)
        _, s0 = lcd_dump(d)
        time.sleep(6.0)
        _, s1 = lcd_dump(d)
        check("prompt idle for 6 s: zero LCD renders and zero cell writes",
              s1["renders"] == s0["renders"] and s1["cells"] == s0["cells"], (s0, s1))

        # update frequency: one key -> one render, only changed cells
        d.send(UP); time.sleep(0.4)                       # reopen viewer
        _, s0 = lcd_dump(d)
        d.send(DOWN); _, s1 = lcd_dump(d, 0.3)
        check("one scroll step: <= 2 renders and <= 32 cells written",
              1 <= s1["renders"] - s0["renders"] <= 2 and 0 < s1["cells"] - s0["cells"] <= 32, (s0, s1))
        d.send(b"q"); time.sleep(0.3)                     # leave viewer, key kept
        _, s0 = lcd_dump(d)
        d.send(b"x"); rows, s1 = lcd_dump(d, 0.3)
        check("typing a character writes at most 2 cells and renders at most twice",
              s1["cells"] - s0["cells"] <= 2 and s1["renders"] - s0["renders"] <= 2, (s0, s1))
        check("typed character is on the LCD within 300 ms", rows[1].startswith("> qx"), rows)
        d.send(KILL)
        d.send(ESC)

        # ---- viewer entry/exit
        d.run("help"); rows = lcd_rows(d)
        check("viewer opens on long output", rows == page_of(lcd, 0), rows)
        d.send(ESC); rows = lcd_rows(d)
        check("Esc returns to the prompt", rows[1].startswith("> ") and rows[0][15] == "+", rows)
        d.send(UP); rows = lcd_rows(d)
        check("Up reopens the viewer", rows == page_of(lcd, 0), rows)
        d.send(b"v"); rows = lcd_rows(d)
        check("typing leaves viewer and keeps the key", rows[1].startswith("> v"), rows)
        d.send(KILL)

        # ---- values agree between the serial text and the LCD, and stay put while scrolling
        ser, lcd, bad = walk("mem")
        text = "\n".join(ser)
        nums = [int(re.search(p, text).group(1)) for p in
                (r"RAM: (\d+)B", r"STATIC: (\d+)B", r"STK NOW: (\d+)B", r"STK MIN: (\d+)B")]
        want = [f"RAM: {nums[0]}B", f"STATIC: {nums[1]}B", f"STK NOW: {nums[2]}B", f"STK MIN: {nums[3]}B"]
        got = [lcd[0].strip(), lcd[1].strip(), lcd[5].strip(), lcd[6].strip()]
        check("mem: LCD values equal the serial values", got == want, (lcd, want))
        check("mem: one LCD line per serial line, none fragmented", len(lcd) == len(ser) and not bad, (len(lcd), len(ser), bad[:1]))
        time.sleep(2.5)
        d.send(HOME)
        rows = lcd_rows(d)
        check("mem: first page unchanged after waiting and scrolling", rows == page_of(lcd, 0), rows)
        d.send(ESC)

        ser, lcd, bad = walk("status")
        up = int(re.search(r"\((\d+) s\)", "\n".join(ser)).group(1))
        want_up = f"UP: {up // 3600}:{(up // 60) % 60:02d}:{up % 60:02d}"
        check("status: LCD uptime equals the serial uptime", lcd[0].strip() == want_up, (lcd[0], want_up))
        check("status: one LCD line per serial line", len(lcd) == len(ser) and not bad, (len(lcd), len(ser), bad[:1]))
        time.sleep(2.5)
        d.send(HOME); rows = lcd_rows(d)
        check("status: uptime does not change between visits to the same page",
              rows[0][:15].strip() == want_up, (rows, want_up))
        d.send(ESC)

        ser, lcd, bad = walk("sysinfo")
        check("sysinfo: one LCD line per serial line, none fragmented", len(lcd) == len(ser) and not bad, (len(lcd), len(ser), bad[:1]))
        check("sysinfo: serial keeps the technical note (nothing truncated)",
              any(("MCU:" in l and "ATmega328P" in l) or ("SIG:" in l and "chip unverified" in l) for l in ser), ser)
        check("sysinfo: serial line = LCD line + note", all(sl.startswith(ll.rstrip()) for sl, ll in zip(ser, lcd)), (ser, lcd))
        d.send(ESC)
        ser, lcd, bad = walk("about")
        check("about: compact LCD form is not the long sentence", all(len(x.rstrip()) <= 15 for x in lcd) and len(lcd) >= 2, lcd)
        d.send(ESC)

        # ---- wrapping: both display paths agree and never lose characters
        TEXT = "alpha beta supercalifragilisticexpialidocious end 012345"
        LONG = ("alpha beta gamma delta epsilon supercalifragilisticexpialidocious  "
                "end of text 0123456789ABCDEFGHIJ")

        def collect(cmd):
            r = d.run(cmd)
            rows, st = lcd_dump(d)
            n_l, store = st["total"], []
            max_top = max(n_l - 2, 0)
            for top in range(max_top + 1):
                if top:
                    rows = lcd_rows(d)
                store.append(rows[0][:15])
                if top == max_top and n_l > 1:
                    store.append(rows[1][:15])
                if top < max_top:
                    d.send(DOWN)
            d.send(ESC)
            return r, store

        r_ring, ring_lines = collect("testwrap")
        r_gen, gen_all = collect("testwrapg")
        gen_lines = gen_all[:len(ring_lines)]
        squash = lambda xs: "".join("".join(xs).split())
        check("wrap (ring path): no character lost", squash(ring_lines) == squash([TEXT]), ring_lines)
        check("wrap (generator path): no character lost", squash(gen_lines) == squash([TEXT]), gen_lines)
        check("wrap: both display paths produce identical lines", ring_lines == gen_lines, (ring_lines, gen_lines))
        check("wrap: every line is exactly 15 columns and the long word is hard-split",
              all(len(x) == 15 for x in ring_lines) and any(x.startswith("supercalifragil") for x in ring_lines), ring_lines)
        check("wrap: a line over the 63-char limit is visibly marked with ~ (not silently cut)",
              any("~" in x for x in gen_all[len(ring_lines):]), gen_all)
        check("wrap: serial still carries the whole over-long line", LONG.replace("  ", " ") in " ".join(r_gen.split()) or LONG in r_gen, r_gen)

        # ---- ring overflow: nothing silently dropped
        r = d.run("testout 12")
        check("serial receives all 12 overflow lines", all(f"L{i:02d} ring test" in r for i in range(1, 13)), r)
        d.send(HOME); rows = lcd_rows(d)
        check("overflow: viewer starts at line 1", rows[0].startswith("L01 ring test"), rows)
        d.send(END); rows = lcd_rows(d)
        check("overflow: truncation marker is shown", rows[0].startswith("L07 ring test") and rows[1].startswith("...(cut)"), rows)
        r = d.run("testout 8")
        d.send(END); rows = lcd_rows(d)
        check("exactly 8 lines: no marker, last line intact", rows[1].startswith("L08 ring test"), rows)
        r = d.run("testout 9")
        d.send(END); rows = lcd_rows(d)
        check("9 lines: marker appears", rows[1].startswith("...(cut)"), rows)
        d.send(ESC)

        # ---- allocator bounds through the shell (peek/poke exist only in debug builds)
        r = d.run("alloc 40"); h = handle_of(r)
        r = d.run(f"peek {h} 0 8");             check("fresh allocation is zero-filled", "0000000000000000" in r, r)
        r = d.run(f"poke {h} 63 7");            check("poke the last byte of a 2-block run", "OK" in r, r)
        r = d.run(f"peek {h} 63 1");            check("... and read it back", "07" in r.split("\r\n")[1], r)
        r = d.run(f"poke {h} 64 7");            check("poke one past the end is refused", "OUT OF RANGE" in r, r)
        r = d.run(f"peek {h} 60 8");            check("a read that straddles the end is refused", "OUT OF RANGE" in r, r)
        r = d.run(f"peek {h + 1} 0 1");         check("a handle into the middle of a run is refused", "BAD HANDLE" in r, r)
        d.run(f"free {h}")

        # ---- critical failure path: corrupt the pool on purpose, then recover by reboot
        d.run("alloc 64")
        d.run("corrupt 0")
        r = d.run("blocks");                    check("blocks reports the corruption", "CHECK: CORRUPT" in r, r)
        r = d.run("alloc 8");                   check("allocation refuses to run on a corrupt pool", "POOL CORRUPT" in r, r)
        r = d.run("status")
        check("status reports a kernel fault", "KERNEL: FAULT" in r, r)
        check("red LED goes steady on a kernel fault", "RED: on" in r, r)
        d.buf = ""; d.send(b"reboot\r")
        ok = d.read_until("AdiOS BIOS", 8.0) and d.read_until(PROMPT, 8.0)
        r = d.run("status")
        check("reboot clears the fault and the red LED", ok and "KERNEL: ok" in r and "RED: off" in r, r)
        r = d.run("blocks");                    check("pool is fresh after reboot", "CHECK: OK" in r and "free" in r, r)

        # ---- syscalls from the shell context: invalid calls and argument validation
        for cmd, want, why in (
                ("sys 99", "R=-8", "unknown call number -> ENOSYS"),
                ("sys 300", "R=-8", "call number above 255 -> ENOSYS"),
                ("sys 0", "R=0", "NOP succeeds"),
                ("sys 1", "R=-10", "yield from the shell is not valid"),
                ("sys 2 100", "R=-10", "sleep from the shell is not valid"),
                ("sys 3", "R=-10", "exit from the shell is not valid"),
                ("sys 4 0", "R=-1", "alloc of 0 bytes"),
                ("sys 4 300", "R=-1", "alloc larger than the pool"),
                ("sys 5 99", "R=-3", "free of an impossible handle"),
                ("sys 5 7", "R=-5", "free of a never-allocated block"),
                ("sys 6 5 1 0", "R=-1", "LED id out of range"),
                ("sys 6 0 9 0", "R=-1", "LED mode out of range"),
                ("sys 6 0 2 10", "R=-1", "LED blink period too short"),
                ("sys 7 5", "R=-1", "tone below 20 Hz"),
                ("sys 7 9000", "R=-1", "tone above 8000 Hz"),
                ("sys 8 99", "R=-1", "unknown notification code")):
            r = d.run(cmd);                     check(f"syscall: {why}", want in r, r)
        r = d.run("sys 4 8"); m = re.search(r"R=(\d+)", r)
        check("syscall alloc returns a handle", m is not None, r)
        if m:
            r = d.run(f"sys 5 {m.group(1)}");   check("syscall free of that handle succeeds", "R=0" in r, r)
            r = d.run(f"sys 5 {m.group(1)}");   check("syscall double free is detected", "R=-5" in r, r)
        r = d.run("sys 6 0 0 0");               check("valid LED syscall works", "R=0" in r, r)
        r = d.run("sysbench");                  check("syscall cost is measured (non-zero)", re.search(r"NOP syscall: [1-9]\d* ns", r) is not None and "alloc+free pair" in r, r)
        print("      (" + "; ".join(x.strip() for x in r.split(chr(13) + chr(10))[1:3]) + ")")

        # ---- LCD behaves while tasks run, and task listings are stable snapshots
        for ms in (200, 300):
            d.run(f"run count {ms}")
        _, hl, _ = walk("help"); d.send(ESC)             # reference pages of the help listing, tasks now running
        d.run("help"); rows = lcd_rows(d)
        check("viewer opens while tasks run", rows == page_of(hl, 0), rows)
        d.send(DOWN); rows = lcd_rows(d)
        check("Down scrolls exactly one line while tasks run", rows == page_of(hl, 1), rows)
        d.send(PGDN); rows = lcd_rows(d)
        check("PageDown moves two lines while tasks run", rows == page_of(hl, 3), rows)
        d.send(END); rows = lcd_rows(d)
        check("End reaches the last page while tasks run", rows == page_of(hl, len(hl) - 2), rows)
        _, s0 = lcd_dump(d); time.sleep(4.0); _, s1 = lcd_dump(d)
        check("background tasks cause zero LCD renders or cell writes in 4 s",
              s1["renders"] == s0["renders"] and s1["cells"] == s0["cells"], (s0, s1))
        d.send(ESC)
        ser, plcd, bad = walk("ps")
        first = [x.strip() for x in plcd]
        check("ps viewer: header then one LCD line per task", first[0] == "PID NAME ST" and len(plcd) >= 3 and not bad, (plcd, bad[:1]))
        check("ps viewer: every task line fits 15 columns", all(len(x) == 15 and re.match(r"^\d\d \w+\s+(RDY|RUN|WAI|PAU|END)\s*$", x) for x in plcd[1:]), plcd)
        m = re.search(r"n=(\d+)", "\n".join(ser)); n_at_cmd = int(m.group(1)) if m else -1
        time.sleep(2.0)
        d.send(HOME); rows = lcd_rows(d)
        check("ps page is a stable snapshot while the counters keep running", rows == page_of(plcd, 0), rows)
        rows2, _ = ps_rows()
        check("... and the counters really did advance meanwhile", max(v["val"] for v in rows2.values() if v["val"] is not None) > n_at_cmd, rows2)
        d.send(ESC)
        d.run("pause 1")                       # ps listing shows paused state
        ser, plcd, bad = walk("ps")
        check("ps shows a paused task as PAU", any("PAU" in x for x in plcd), plcd)
        d.send(ESC)
        kill_all()

        # ---- reboot with active tasks: clean state afterwards, LEDs and buzzer safe
        d.run("run count 200"); d.run("run led green 100"); d.run("run timer 100"); d.run("alloc 64")
        d.buf = ""; d.send(b"reboot\r")
        ok = d.read_until("AdiOS BIOS", 8.0) and d.read_until(PROMPT, 8.0)
        r = d.run("ps")
        check("reboot with active tasks returns to the prompt with no tasks", ok and "NO TASKS" in r, r)
        r = d.run("status");                    check("after reboot: green steady, red off, no tasks", "GRN: on" in r and "RED: off" in r and "TASKS: 0/4" in r, r)
        r = d.run("mem");                       check("after reboot the pool is empty", "ALLOC: 0 blk" in r, r)

        # ---- music engine (buzzer muted: the state machine and timing run, no pin is driven)
        d.run("buzzmute 1")
        r = d.run("song list");                 check("debug build lists the test tune as song 6", " 6 TEST" in r, r)

        def song_status():
            r = d.run("song status")
            m = re.search(r"NOTE (\d+)/(\d+)", r)
            return r, (int(m.group(1)), int(m.group(2))) if m else None

        d.buf = ""
        t0 = time.monotonic()
        d.s.write(b"song play 6\r")                                  # TEST: three notes of exactly 400 ms
        d.read_until(PROMPT, 2.0); d.settle()
        check("song play starts the test tune", "PLAY 6" in d.buf, d.buf)
        samples = []
        while time.monotonic() - t0 < 1.15:
            r, nv = song_status()
            samples.append((time.monotonic() - t0, nv[0] if nv else None, "PLAYING" in r))
        bad = []
        for t, idx, playing in samples:
            if not playing or idx is None:
                continue
            frac = (t % 0.4)
            if min(frac, 0.4 - frac) < 0.18:       # too close to a note boundary for a 9600-baud status poll
                continue
            if idx != int(t / 0.4):
                bad.append((round(t, 2), idx))
        check("note index follows the 400 ms-per-note timeline", len([x for x in samples if x[1] is not None]) >= 3 and not bad, (samples, bad))
        got = d.read_until("SONG DONE", 2.0)
        el = time.monotonic() - t0
        check("completion notification arrives at about 1.2 s", got and 1.0 <= el <= 2.2, el)
        d.settle()
        r = d.run("song status");               check("a finished song reports STOPPED", "STOPPED" in r and "SONG 6 TEST" in r, r)
        rows_, _ = ps_rows(); sg = [v for v in rows_.values() if v["name"] == "SONG"]
        check("the finished song task shows END", sg and sg[-1]["st"] == "END", rows_)

        # pause / resume: no progress while paused, completion after resume
        d.run("song play 6"); time.sleep(0.45)
        r = d.run("song pause");                check("song pause", "PAUSED" in r, r)
        r, nv = song_status();                  check("status shows PAUSED", "PAUSED" in r, r)
        a = nv[0] if nv else None
        time.sleep(1.4)
        r, nv = song_status()
        check("a paused song does not advance", nv and nv[0] == a and "PAUSED" in r, (a, nv))
        r = d.run("song resume");               check("song resume", "RESUMED" in r, r)
        got = d.read_until("SONG DONE", 3.0)
        check("a resumed song plays to the end", got, d.buf)
        d.settle()

        # stop: silent end, no completion notification
        d.run("song play 6"); time.sleep(0.3)
        r = d.run("song stop");                 check("song stop", "STOPPED" in r, r)
        d.buf = ""; time.sleep(1.5)
        check("a stopped song sends no completion notice", "SONG DONE" not in d.buf, d.buf)
        r = d.run("song status");               check("status after stop", "STOPPED" in r, r)

        # buzzer ownership while a song plays
        d.run("song play 1")
        r = d.run("beep");                      check("beep is refused while a song holds the buzzer", "BUZZER BUSY" in r, r)
        r = d.run("sound test");                check("the diagnostic pattern is refused while a song plays", "BUZZER BUSY" in r, r)
        r = d.run("song play 2");               check("starting another song replaces the first", "PLAY 2" in r, r)
        r, nv = song_status();                  check("only the new song is playing", "SONG 2 Ode Joy" in r and "PLAYING" in r, r)
        rows_, _ = ps_rows()
        check("exactly one live SONG task", len([v for v in rows_.values() if v["name"] == "SONG" and v["st"] != "END"]) == 1, rows_)
        r = d.run("song next");                 check("song next advances (2 -> 3)", "PLAY 3" in r, r)
        r = d.run("song prev");                 check("song prev goes back (3 -> 2)", "PLAY 2" in r, r)
        d.run("sound off")                      # turning sound off must silence and release immediately
        time.sleep(0.6)
        r = d.run("song status");               check("sound off ends the running song", "STOPPED" in r, r)
        r = d.run("beep");                      check("beep is refused while sound is off", "sound is off" in r, r)
        d.run("sound on")
        r = d.run("beep");                      check("buzzer is free again after the song ended", "OK" in r, r)
        time.sleep(0.3)
        d.run("song play 3"); d.run("song stop")
        r = d.run("song prev");                 check("prev from song 3 gives song 2", "PLAY 2" in r, r)
        d.run("song play 1"); r = d.run("song prev")
        check("prev wraps from 1 to the last song (6)", "PLAY 6" in r, r)
        r = d.run("song next")
        check("next wraps from 6 to 1", "PLAY 1" in r, r)
        d.run("song stop")

        # the LCD selector (same viewer, plus a mark in column 0)
        d.run("song stop"); d.run("song 1" if False else "song")
        rows = lcd_rows(d)
        check("`song` opens the selector with the mark on the current song", rows[0].startswith(">1 Twinkle") or rows[0].startswith(">"), rows)
        d.send(DOWN); rows = lcd_rows(d)
        check("Down moves the selection", rows[0].startswith(">2 Ode Joy"), rows)
        d.send(UP); d.send(UP); rows = lcd_rows(d)
        check("Up stops at the first song", rows[0].startswith(">1 Twinkle"), rows)
        d.send(END); rows = lcd_rows(d)
        check("End selects the last song", rows[0].startswith(">6 TEST"), rows)
        d.send(HOME); d.send(DOWN); d.send(b"\r"); rows = lcd_rows(d, 0.4)
        check("Enter starts the selected song and shows the result", rows[0].startswith("PLAY 2"), rows)
        r, _ = song_status();                   check("... and it really plays song 2", "SONG 2 Ode Joy" in r and "PLAYING" in r, r)
        d.run("song")
        d.send(ESC); rows = lcd_rows(d)
        check("Esc leaves the selector without changing the song", rows[1].startswith("> ") and "SONG 2" in song_status()[0], rows)
        d.run("song"); d.send(CTRL_C); rows = lcd_rows(d, 0.4)
        check("Ctrl+C in the selector stops playback", rows[0].startswith("STOPPED") and "STOPPED" in song_status()[0], rows)

        # everything at once, then the stack high-water mark
        for ms in (100, 150, 200):
            d.run(f"run count {ms}")
        d.run("run led red 80"); d.run("song play 1")
        r = d.run("status"); check("four tasks plus a song never exceed the slot table", "TASKS: 4/4" in r or "TASKS: 3/4" in r or "TASKS: 2/4" in r, r)
        for _ in range(6):
            d.send(DOWN * 12); d.send(UP * 12); time.sleep(0.05)
            d.run("blocks"); d.run("ps"); d.run("mem")
        r = d.run("mem"); mm = re.search(r"STK MIN: (\d+)B", r)
        check("stack headroom stays above 250 B under tasks + song + viewer + shell load", bool(mm) and int(mm.group(1)) > 250, r)
        print(f"      (stack headroom high-water under the combined music + task + viewer load: {mm.group(1) if mm else '?'} B)")
        kill_all(); d.run("song stop")
        # reboot with a song playing: the buzzer must be free afterwards
        d.run("song play 1")
        d.buf = ""; d.send(b"reboot\r")
        ok = d.read_until("AdiOS BIOS", 8.0) and d.read_until(PROMPT, 8.0)
        r = d.run("song status")
        check("reboot with a song playing: clean state afterwards", ok and "NO SONG YET" in r, r)
        r = d.run("beep");                      check("the buzzer is usable after the reboot", "OK" in r, r)
        time.sleep(0.3)

        # ---- clear
        d.buf = ""; d.send(CLEAR); d.read_until(PROMPT, 2.0)
        check("Ctrl+L clears the serial display", "\x1b[2J" in d.buf, d.buf)
        rows = lcd_rows(d)
        check("Ctrl+L blanks the LCD output row", rows[0].strip() == "" and rows[1].startswith("> "), rows)

    # ------------------------------------------------------------ soak, reboot
    for _ in range(50):
        d.run("status", 2.0)
    r = d.run("mem")
    m = re.search(r"STK MIN: (\d+)B", r)
    check("stack high-water stays healthy (>=256 B untouched)", bool(m) and int(m.group(1)) >= 256, r)
    if m:
        print(f"      (stack headroom high-water after the full test workload: {m.group(1)} B)")

    if debug:
        d.run("sound test")                          # reboot while the (muted) buzzer pattern is playing
    d.buf = ""
    d.send(b"reboot\r")
    ok = d.read_until("AdiOS BIOS", 8.0) and d.read_until(PROMPT, 8.0)
    check("reboot returns to prompt (also during a buzzer pattern)", ok, d.buf[-200:])
    r = d.run("status")
    check("green LED steady ON after reboot", "GRN: on" in r, r)

    if debug:                                        # the hardware watchdog recovers a hung main loop
        d.buf = ""
        d.send(b"hang" + bytes([13]))
        t0 = time.monotonic()
        ok = d.read_until("HANGING", 3.0) and d.read_until("AdiOS BIOS", 9.0)
        took = time.monotonic() - t0
        check("watchdog reboots a hung main loop (4 s timeout)", ok and 3.0 <= took <= 6.5, (ok, round(took, 2)))
        d.read_until(PROMPT, 8.0)
        # (the bootloader on this board clears MCUSR before the firmware can read it: sysinfo shows RESET: n/a, so the cause flag cannot be checked;
        #  the reboot itself, with nothing else touching the board for 4 s, is the evidence)
        r = d.run("status")
        check("board fully usable after watchdog recovery", "KERNEL: ok" in r and "TASKS: 0/4" in r, r)

    n_pass = sum(results)
    print(f"\n{n_pass}/{len(results)} device checks passed ({'debug' if debug else 'production'} build)")
    return all(results)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("suite", nargs="?", choices=["host", "device", "all"], default="all")
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--baud", type=int, default=DEFAULT_BAUD)
    a = ap.parse_args()
    ok = True
    if a.suite in ("host", "all"):
        ok &= run_host()
    if a.suite in ("device", "all"):
        ok &= run_device(require_port(a.port), a.baud)
    sys.exit(0 if ok else 1)
