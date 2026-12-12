"""Mutation check: copy the kernel sources into build/mut/, break ONE behaviour, rebuild the unit
test against the broken copy and require it to FAIL. A mutant that survives means the test suite
cannot detect that bug. The real sources are never modified.

    python tests\\host\\mutation.py            # all mutants
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "firmware" / "adios" / "src"
TESTS = ROOT / "tests" / "host"
WORK = ROOT / "build" / "mut"

NL = "\n"
# (test file, source file relative to src, description, old text, new text)
MUTANTS = [
    # ---- allocator ----
    ("test_pool.cpp", "kernel/pool.cpp", "double-free detection removed",
     "if (!(used_mask & bit(i))) return POOL_E_DOUBLE;", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "ownership check removed",
     "if (owner_of[i] != owner) return POOL_E_OWNER;", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "read bound off by one",
     "n > size - off) return POOL_E_RANGE;" + NL + "  memcpy(dst", "n > size - off + 1) return POOL_E_RANGE;" + NL + "  memcpy(dst"),
    ("test_pool.cpp", "kernel/pool.cpp", "generation not advanced on free",
     "gen_of[i] = (uint8_t)((gen_of[i] + 1) & 7);", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "memory not zeroed on allocation",
     "memset(pool[i + k], 0, POOL_BLOCK_SIZE);", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "corruption check: head bit on free block ignored",
     "if (head_mask & (uint8_t)~used_mask) return false;", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "run owner consistency not checked",
     "|| owner_of[j] != owner_of[i]) return false;", ") return false;"),
    ("test_pool.cpp", "kernel/pool.cpp", "task cleanup frees nothing",
     "if ((head_mask & bit(i)) && owner_of[i] == owner) {", "if (0) {"),
    ("test_pool.cpp", "kernel/pool.cpp", "stale handle accepted (generation ignored)",
     "|| gen_of[i] != g) return POOL_E_HANDLE;", ") return POOL_E_HANDLE;"),
    ("test_pool.cpp", "kernel/pool.cpp", "allocator ignores contiguity",
     "if (used_mask & bit((uint8_t)(i + k))) { ok = 0; break; }", "if (k == 0 && (used_mask & bit(i))) { ok = 0; break; }"),
    # ---- scheduler ----
    ("test_sched.cpp", "kernel/sched.cpp", "rollover-unsafe deadline compare",
     "return (int32_t)(now - deadline) >= 0;", "return now >= deadline;"),
    ("test_sched.cpp", "kernel/sched.cpp", "resume ignores that the task was sleeping",
     "t->state = (t->flags & F_WASWAIT) ? TS_WAITING : TS_READY;", "t->state = TS_READY;"),
    ("test_sched.cpp", "kernel/sched.cpp", "task memory not released on termination",
     "  pool_free_owner(t->pid);                               // task-owned memory always goes back" + NL, ""),
    ("test_sched.cpp", "kernel/sched.cpp", "round robin always starts at slot 0",
     "uint8_t i = (uint8_t)((last + k) % SCHED_SLOTS);", "uint8_t i = (uint8_t)((k - 1) % SCHED_SLOTS);"),
    ("test_sched.cpp", "kernel/sched.cpp", "paused tasks still run",
     "if (t->state != TS_READY) continue;                  // PAUSED / TERMINATED never run",
     "if (t->state != TS_READY && t->state != TS_PAUSED) continue;"),
    ("test_sched.cpp", "kernel/sched.cpp", "overrun protection disabled",
     "if (clock_us && dt > SCHED_OVERRUN_US) {", "if (0) {"),
    ("test_sched.cpp", "kernel/sched.cpp", "failed start leaks the task's memory",
     "  if (r != SCHED_OK) {" + NL + "    pool_free_owner(pid);" + NL, "  if (r != SCHED_OK) {" + NL),
    ("test_sched.cpp", "kernel/sched.cpp", "periodic sleep bursts to catch up",
     "if (reached(now, next)) next = now + period_ms;", ""),
    ("test_sched.cpp", "kernel/sched.cpp", "stop hook not called on termination",
     "if (stop) stop(t);", ""),
    ("test_sched.cpp", "kernel/sched.cpp", "finished slots are never reused",
     "if (tcb[i].state == TS_TERMINATED) t = &tcb[i];", "if (0) t = &tcb[i];"),
    ("test_sched.cpp", "kernel/sched.cpp", "pid collision allowed",
     "if (!pid_used(p)) return p;", "return p;"),
    ("test_sched.cpp", "kernel/sched.cpp", "start() not charged to the new task",
     "  cur = t;                                               // services used by start() are charged to the new task" + NL, ""),
    ("test_sched.cpp", "kernel/sched.cpp", "sleep deadline off by one",
     "t->wake = now + ms;", "t->wake = now + ms + 1;"),
]


def parse_meta(test: Path):
    text = test.read_text()
    srcs = re.findall(r"//\s*SOURCES:\s*(.*)", text)
    defs = re.findall(r"//\s*DEFINES:\s*(.*)", text)
    return (srcs[0].split() if srcs else []), (defs[0].split() if defs else [])


def build_and_run(test_name, mutated_root, extra_defs):
    test = TESTS / test_name
    srcs, defs = parse_meta(test)
    exe = WORK / (test_name + ".exe")
    cmd = ["g++", "-std=c++11", "-w"] + [f"-D{d}" for d in defs + extra_defs]
    for d in ("utils", "kernel", "config"):
        cmd += [f"-I{mutated_root / d}"]
    cmd += [str(test)]
    for s in srcs:
        # sources are declared relative to the test; redirect them to the mutated copy
        rel = Path(s).as_posix().split("firmware/adios/src/")[-1]
        cmd.append(str(mutated_root / rel))
    cmd += ["-o", str(exe)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        return "build-error", r.stderr[-300:]
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    return ("pass" if r.returncode == 0 else "fail"), r.stdout[-200:]


def main():
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True)
    survived = 0
    for n, (test, src, desc, old, new) in enumerate(MUTANTS, 1):
        mroot = WORK / f"m{n}"
        shutil.copytree(SRC, mroot)
        p = mroot / src
        text = p.read_text()
        if old not in text:
            print(f"[BAD MUTANT] #{n} {desc}: pattern not found in {src}")
            survived += 1
            continue
        p.write_text(text.replace(old, new, 1))
        status, out = build_and_run(test, mroot, [])
        killed = status in ("fail", "build-error")
        print(f"[{'killed' if killed else 'SURVIVED'}] #{n:2d} {desc}  ({status})")
        if not killed:
            survived += 1
    # controls: the unmodified copy must pass every test, otherwise "killed" would be meaningless
    clean = WORK / "clean"
    shutil.copytree(SRC, clean)
    ok = survived == 0
    for tname in sorted({m[0] for m in MUTANTS}):
        status, _ = build_and_run(tname, clean, [])
        print(f"control {tname} (unmodified sources): {status}")
        ok = ok and status == "pass"
    print(f"{len(MUTANTS) - survived}/{len(MUTANTS)} mutants killed")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
