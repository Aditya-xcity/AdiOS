"""Full regression: host tests, then every firmware profile is built, uploaded and tested on the real board.

    python tools/regress.py [--port COM11] [--skip-host] [--soak-minutes 5]

Order: production (serial suite), debug (serial suite + LCD frame-buffer checks), mem (link suite + soak),
lang, cpu, and finally the production image is restored on the board. Writes build/regress.log and prints a
one-line verdict per step. Takes about 45 minutes. Close terminal.py first (it holds the port).
"""
import argparse
import subprocess
import sys
import time

from _common import ROOT

PY = sys.executable


def step(name, cmd, log):
    t0 = time.time()
    log.write(f"\n===== {name}: {' '.join(cmd)}\n")
    log.flush()
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace")
    log.write(r.stdout + r.stderr)
    log.flush()
    tail = [l for l in (r.stdout + r.stderr).splitlines() if "passed" in l or "SOAK" in l or "FUZZ" in l or "APPSTRESS" in l or "mutants killed" in l]
    print(f"[{'ok' if r.returncode == 0 else 'FAIL'}] {name} ({time.time() - t0:.0f} s)  {tail[-1] if tail else ''}")
    return r.returncode == 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM11")
    ap.add_argument("--skip-host", action="store_true")
    ap.add_argument("--soak-minutes", type=float, default=5)
    a = ap.parse_args()
    port = ["--port", a.port]
    ok = True
    with open(ROOT / "build" / "regress.log", "w", encoding="utf-8") as log:
        if not a.skip_host:
            ok &= step("host tests + mutation", [PY, "tools/test.py", "host"], log)
        ok &= step("upload production", [PY, "tools/upload.py"] + port, log)
        ok &= step("production serial suite", [PY, "tools/test.py", "device"] + port, log)
        ok &= step("shell/UART fuzz (production)", [PY, "tools/fuzzdev.py", "--rounds", "300", "--seed", "11"] + port, log)
        ok &= step("upload debug", [PY, "tools/upload.py", "--debug"] + port, log)
        ok &= step("debug serial + LCD buffer suite", [PY, "tools/test.py", "device"] + port, log)
        ok &= step("upload mem", [PY, "tools/upload.py", "--vm", "--no-music"] + port, log)
        ok &= step("link suite", [PY, "tools/linkdev.py"] + port, log)
        ok &= step("shell/UART fuzz (mem)", [PY, "tools/fuzzdev.py", "--rounds", "300", "--seed", "13"] + port, log)
        ok &= step("link soak", [PY, "tools/soak.py", "--minutes", str(a.soak_minutes)] + port, log)
        ok &= step("upload lang", [PY, "tools/upload.py", "--lang", "--no-music"] + port, log)
        ok &= step("shell/UART fuzz (lang)", [PY, "tools/fuzzdev.py", "--rounds", "250", "--seed", "21"] + port, log)
        ok &= step("AdiScript suite", [PY, "tools/langdev.py"] + port, log)
        ok &= step("upload cpu", [PY, "tools/upload.py", "--cpu"] + port, log)
        ok &= step("CPU suite", [PY, "tools/cpudev.py"] + port, log)
        ok &= step("CPU garbage-program fuzz", [PY, "tools/cpufuzz.py", "--rounds", "40"] + port, log)
        ok &= step("upload arcade", [PY, "tools/upload.py", "--arcade"] + port, log)
        ok &= step("arcade suite (games, animations, repeated launches)", [PY, "tools/arcadedev.py"] + port, log)
        ok &= step("upload cpu+gfx", [PY, "tools/upload.py", "--cpu", "--gfx"] + port, log)
        ok &= step("application ports suite", [PY, "tools/appdev.py"] + port, log)
        ok &= step("application stress (60 launches)", [PY, "tools/appstress.py", "--launches", "60"] + port, log)
        ok &= step("restore production", [PY, "tools/upload.py"] + port, log)
    print("REGRESSION", "PASS" if ok else "FAIL", "(details: build/regress.log)")
    sys.exit(0 if ok else 1)
