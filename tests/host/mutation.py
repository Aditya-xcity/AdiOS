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

# (test file, source file relative to src, description, old text, new text)
MUTANTS = [
    ("test_pool.cpp", "kernel/pool.cpp", "double-free detection removed",
     "if (!(used_mask & bit(i))) return POOL_E_DOUBLE;", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "ownership check removed",
     "if (owner_of[i] != owner) return POOL_E_OWNER;", ""),
    ("test_pool.cpp", "kernel/pool.cpp", "allocation size bound off by one",
     "n > size - off) return POOL_E_RANGE;\n  memcpy(dst", "n > size - off + 1) return POOL_E_RANGE;\n  memcpy(dst"),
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
        # baseline sanity: the unmodified copy must pass (done once below)
        status, out = build_and_run(test, mroot, [])
        killed = status in ("fail", "build-error")
        print(f"[{'killed' if killed else 'SURVIVED'}] #{n:2d} {desc}  ({status})")
        if not killed:
            survived += 1
    # control: unmodified copy must pass, otherwise "killed" above would be meaningless
    clean = WORK / "clean"
    shutil.copytree(SRC, clean)
    status, _ = build_and_run("test_pool.cpp", clean, [])
    print(f"control (unmodified sources): {status}")
    ok = status == "pass" and survived == 0
    print(f"{len(MUTANTS) - survived}/{len(MUTANTS)} mutants killed")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
