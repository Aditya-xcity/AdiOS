"""Full regression: host tests, then every firmware profile on the board, then the production image is restored.

    python tools/regress.py [--port PORT] [--skip-host] [--soak-minutes N] [--resume] [--only NAME] [--min-free-mb N]

Results are stored per stage in build/regress_state.json. With --resume a stage is skipped when it already passed against the same
input: the SHA-256 of the firmware image it ran on (device stages) or of the firmware, test and tool sources (host stage). Any change
to those inputs invalidates the stored result, so a skipped stage is never a stale one.

Free memory is checked between stages and while a stage runs. If it falls too low the stage is stopped, completed results stay in the
state file and the run exits with status 3; run again with --resume.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

from _common import DEFAULT_PORT, ROOT, require_port
from build import build, build_dir_for

PY = sys.executable
STATE = ROOT / "build" / "regress_state.json"
LOG = ROOT / "build" / "regress.log"
LOW_MB = 250                                    # a running stage is stopped below this much free RAM


def free_mb():
    if os.name == "nt":
        import ctypes

        class MS(ctypes.Structure):
            _fields_ = [("l", ctypes.c_ulong), ("load", ctypes.c_ulong), ("tp", ctypes.c_ulonglong), ("ap", ctypes.c_ulonglong),
                        ("tpf", ctypes.c_ulonglong), ("apf", ctypes.c_ulonglong), ("tv", ctypes.c_ulonglong), ("av", ctypes.c_ulonglong),
                        ("ae", ctypes.c_ulonglong)]
        m = MS()
        m.l = ctypes.sizeof(MS)
        ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
        return int(m.ap // (1 << 20))
    try:
        for line in open("/proc/meminfo"):
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) // 1024
    except OSError:
        pass
    return 1 << 20


def hash_files(paths):
    h = hashlib.sha256()
    for p in sorted(paths):
        h.update(str(p.relative_to(ROOT)).encode())
        h.update(p.read_bytes())
    return h.hexdigest()[:16]


def host_key():
    files = [p for d in ("firmware", "tests/host") for p in (ROOT / d).rglob("*") if p.is_file() and "__pycache__" not in p.parts]
    files += [p for p in (ROOT / "tools").glob("*.py")]
    return hash_files(files)


def image_hash(hexpath):
    """SHA-256 of the flash image with the embedded build date and time neutralised (`version` prints __DATE__ __TIME__, so two builds of
    identical source otherwise differ)."""
    import re
    mem = {}
    for line in Path(hexpath).read_text().splitlines():
        if not line.startswith(":") or line[7:9] != "00":
            continue
        n, addr = int(line[1:3], 16), int(line[3:7], 16)
        for i in range(n):
            mem[addr + i] = int(line[9 + 2 * i:11 + 2 * i], 16)
    img = bytearray(mem.get(i, 0xFF) for i in range(max(mem) + 1))
    img = re.sub(rb"[A-Z][a-z]{2} [ 0-9]\d 20\d\d \d\d:\d\d:\d\d", b"#" * 20, bytes(img))
    return hashlib.sha256(img).hexdigest()[:16]


def image_key(flags):
    rc = build("adios", "arduino:avr:uno", **flags)                 # compile only; cached when nothing changed
    if rc:
        sys.exit(f"build failed for {flags}")
    hexf = build_dir_for("adios", **{"debug": False, **flags}) / "adios.ino.hex"
    return image_hash(hexf)


def load_state():
    try:
        return json.loads(STATE.read_text())
    except (OSError, ValueError):
        return {}


def save_state(state):
    STATE.parent.mkdir(exist_ok=True)
    STATE.write_text(json.dumps(state, indent=1))


def run_stage(name, cmd, log):
    """Runs one stage, watching free memory. Returns (ok, summary, interrupted)."""
    t0 = time.time()
    log.write(f"\n===== {name}: {' '.join(cmd)}\n")
    log.flush()
    out = ROOT / "build" / "_stage.out"
    with open(out, "w", encoding="utf-8", errors="replace") as f:
        p = subprocess.Popen(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT)
        while p.poll() is None:
            time.sleep(5)
            if free_mb() < LOW_MB:
                p.kill()
                p.wait()
                log.write("STOPPED: free memory below %d MB\n" % LOW_MB)
                print(f"[STOPPED] {name}: free memory below {LOW_MB} MB; completed results are kept, re-run with --resume")
                return False, "interrupted (low memory)", True
    text = out.read_text(encoding="utf-8", errors="replace")
    log.write(text)
    log.flush()
    keys = ("passed", "SOAK", "FUZZ", "APPSTRESS", "mutants killed", "CPUFUZZ")
    tail = [l.strip() for l in text.splitlines() if any(k in l for k in keys)]
    summary = tail[-1] if tail else ""
    ok = p.returncode == 0
    print(f"[{'ok' if ok else 'FAIL'}] {name} ({time.time() - t0:.0f} s)  {summary}")
    return ok, summary, False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--skip-host", action="store_true")
    ap.add_argument("--soak-minutes", type=float, default=5)
    ap.add_argument("--resume", action="store_true", help="skip stages that already passed against the same inputs")
    ap.add_argument("--only", help="run only stages whose name contains this text")
    ap.add_argument("--min-free-mb", type=int, default=600, help="wait for this much free memory before starting a stage")
    a = ap.parse_args()
    a.port = require_port(a.port)
    port = ["--port", a.port]
    soak = str(a.soak_minutes)

    # (group, build flags, upload args, [(stage, command)])
    groups = [
        ("host", None, [], [("host tests + mutation", [PY, "tools/test.py", "host"])]),
        ("production", {}, [], [
            ("production serial suite", [PY, "tools/test.py", "device"] + port),
            ("shell/UART fuzz (production)", [PY, "tools/fuzzdev.py", "--rounds", "300", "--seed", "11"] + port)]),
        ("debug", {"debug": True}, ["--debug"], [
            ("debug serial + LCD buffer suite", [PY, "tools/test.py", "device"] + port)]),
        ("mem", {"vm": True, "no_music": True}, ["--vm", "--no-music"], [
            ("link suite", [PY, "tools/linkdev.py"] + port),
            ("shell/UART fuzz (mem)", [PY, "tools/fuzzdev.py", "--rounds", "300", "--seed", "13"] + port),
            ("link soak", [PY, "tools/soak.py", "--minutes", soak] + port)]),
        ("lang", {"lang": True, "no_music": True}, ["--lang", "--no-music"], [
            ("shell/UART fuzz (lang)", [PY, "tools/fuzzdev.py", "--rounds", "250", "--seed", "21"] + port),
            ("AdiScript suite", [PY, "tools/langdev.py"] + port)]),
        ("cpu", {"cpu": True}, ["--cpu"], [
            ("CPU suite", [PY, "tools/cpudev.py"] + port),
            ("CPU garbage-program fuzz", [PY, "tools/cpufuzz.py", "--rounds", "40"] + port)]),
        ("arcade", {"arcade": True}, ["--arcade"], [
            ("arcade suite (games, animations, repeated launches)", [PY, "tools/arcadedev.py"] + port)]),
        ("cpu+gfx", {"cpu": True, "gfx": True}, ["--cpu", "--gfx"], [
            ("application ports suite", [PY, "tools/appdev.py"] + port),
            ("application stress (60 launches)", [PY, "tools/appstress.py", "--launches", "60"] + port)]),
    ]

    state = load_state()
    ok_all = True
    touched_board = False
    with open(LOG, "a", encoding="utf-8") as log:
        for gname, flags, up, stages in groups:
            if gname == "host" and a.skip_host:
                continue
            key = host_key() if flags is None else image_key(flags)
            pending = []
            for name, cmd in stages:
                if a.only and a.only not in name:
                    continue
                st = state.get(name)
                if a.resume and st and st.get("ok") and st.get("key") == key:
                    print(f"[skip] {name}: passed earlier on the same input ({st['summary']})")
                    continue
                pending.append((name, cmd))
            if not pending:
                continue
            waited = 0
            while free_mb() < a.min_free_mb and waited < 300:
                print(f"waiting for memory: {free_mb()} MB free")
                time.sleep(15)
                waited += 15
            if free_mb() < a.min_free_mb:
                print("STOPPED: not enough free memory; completed results are saved, re-run with --resume")
                sys.exit(3)
            if flags is not None:
                touched_board = True
                ok, _, intr = run_stage(f"upload {gname}", [PY, "tools/upload.py"] + up + port, log)
                if not ok:
                    ok_all = False
                    continue
            for name, cmd in pending:
                ok, summary, intr = run_stage(name, cmd, log)
                state[name] = {"ok": ok, "summary": summary, "key": key, "when": time.strftime("%Y-%m-%d %H:%M:%S")}
                save_state(state)
                if intr:
                    sys.exit(3)
                ok_all &= ok
        if touched_board:
            ok, _, _ = run_stage("restore production", [PY, "tools/upload.py"] + port, log)
            ok_all &= ok
    print("REGRESSION", "PASS" if ok_all else "FAIL", "(details: build/regress.log, build/regress_state.json)")
    sys.exit(0 if ok_all else 1)


if __name__ == "__main__":
    main()
