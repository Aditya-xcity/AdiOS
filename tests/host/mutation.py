"""Mutation check: copy the kernel sources into build/mut/, break ONE behaviour, rebuild the unit
test against the broken copy and require it to FAIL. A mutant that survives means the test suite
cannot detect that bug. The real sources are never modified.

    python tests\\host\\mutation.py            # all mutants
"""
import os
import re
import shutil
import stat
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
    # ---- music ----
    ("test_music.cpp", "kernel/music_core.cpp", "wrong frequency in the table",
     "415, 440, 466", "415, 450, 466"),
    ("test_music.cpp", "kernel/music_core.cpp", "wrong duration table",
     "{ 1, 2, 3, 4, 6, 8, 12, 16 }", "{ 1, 2, 3, 4, 6, 8, 12, 15 }"),
    ("test_music.cpp", "kernel/music_core.cpp", "gap not clamped",
     "if (gap > 50) gap = 50;", ""),
    ("test_music.cpp", "kernel/music_core.cpp", "rests get a gap too",
     "if (pitch != 0) {", "if (1) {"),
    ("test_music.cpp", "kernel/music.cpp", "note timing drifts (relative to call time)",
     "t->wake += sound_ms;", "t->wake = now + sound_ms;"),
    ("test_music.cpp", "kernel/music.cpp", "gap timing drifts",
     "t->wake += gap_ms;", "t->wake = now + gap_ms;"),
    ("test_music.cpp", "kernel/music.cpp", "resume does not restart the timeline",
     "  t->wake = now;                                           // timeline restarts; the current note plays again from its start" + NL, ""),
    ("test_music.cpp", "kernel/music.cpp", "resume does not replay the note",
     "from its start" + NL + "  t->u[2] = 0;" + NL, "from its start" + NL),
    ("test_music.cpp", "kernel/music.cpp", "stop hook does not release the buzzer",
     "void music_stop_hook(Tcb* t) { buzzer_release(t->pid); }", "void music_stop_hook(Tcb* t) { (void)t; }"),
    ("test_music.cpp", "kernel/music.cpp", "pause does not silence the buzzer",
     "void music_pause(Tcb* t) { buzzer_note(t->pid, 0); }", "void music_pause(Tcb* t) { (void)t; }"),
    ("test_music.cpp", "kernel/music.cpp", "lost buzzer is ignored",
     "if (sys_tone(music_freq(pitch)) < 0) { sys_exit(); return; }", "sys_tone(music_freq(pitch));"),
    ("test_music.cpp", "kernel/music.cpp", "no completion notification",
     "    sys_notify(NOTE_SONG_DONE);" + NL, ""),
    ("test_music.cpp", "kernel/music.cpp", "song id upper bound not checked",
     "if (id < 1 || id > music_song_count()) return SCHED_E_ARG;", "if (id < 1) return SCHED_E_ARG;"),
    ("test_music.cpp", "kernel/music.cpp", "sound-off check removed",
     "  if (!buzzer_enabled()) return SCHED_E_OFF;" + NL, ""),
    ("test_music.cpp", "kernel/music.cpp", "buzzer claim result ignored",
     "if (sys_tone(0) < 0) return SCHED_E_BUSY;", "sys_tone(0);"),
    ("test_music.cpp", "kernel/music.cpp", "a new song does not stop the old one",
     "  music_stop();                                            // one buzzer: a new song replaces the old one" + NL, ""),
    ("test_music.cpp", "kernel/songs.cpp", "transcription typo: Fur Elise duration",
     "N(B4,U2),N(R,U1),N(E4,U1),N(GS4,U1),N(B4,U1),", "N(B4,U2),N(R,U1),N(E4,U1),N(GS4,U2),N(B4,U1),"),
    ("test_music.cpp", "kernel/songs.cpp", "transcription typo: Ode to Joy final note",
     "N(D4,U6),N(C4,U2),N(C4,U8),", "N(D4,U6),N(C4,U2),N(D4,U8),"),
    ("test_music.cpp", "kernel/songs.cpp", "transcription typo: Twinkle opening",
     "N(C4,U4),N(C4,U4),N(G4,U4),N(G4,U4),", "N(C4,U4),N(C4,U4),N(F4,U4),N(G4,U4),"),
    ("test_music.cpp", "kernel/songs.cpp", "transcription typo: Jingle Bells bar length",
     "N(G4,U4),N(G4,U4),N(F4,U4),N(D4,U4),  N(C4,U16),", "N(G4,U4),N(G4,U4),N(F4,U4),N(D4,U8),  N(C4,U16),"),
    # ---- virtual memory ----
    ("test_vm.cpp", "kernel/vm.cpp", "FIFO refreshes the age on a hit (behaves like LRU)",
     "if (vm.policy == VM_LRU) make_newest((uint8_t)slot, vm.f[slot].age);", "make_newest((uint8_t)slot, vm.f[slot].age);"),
    ("test_vm.cpp", "kernel/vm.cpp", "LRU never refreshes on a hit (behaves like FIFO)",
     "if (vm.policy == VM_LRU) make_newest((uint8_t)slot, vm.f[slot].age);", "if (0) make_newest((uint8_t)slot, vm.f[slot].age);"),
    ("test_vm.cpp", "kernel/vm.cpp", "writes do not mark the frame dirty",
     "      vm.f[slot].flags |= FL_DIRTY;" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "dirty frames evicted without write-back (data loss)",
     "if ((fr->flags & FL_DIRTY) && !writeback((uint8_t)slot)) { tried |= (uint8_t)(1u << slot); continue; }", ""),
    ("test_vm.cpp", "kernel/vm.cpp", "failed write-back not marked pinned",
     "    vm.f[slot].flags |= FL_PINNED;" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "write-back leaves the frame dirty",
     "vm.f[slot].flags &= (uint8_t)~(FL_DIRTY | FL_PINNED);", "vm.f[slot].flags &= (uint8_t)~FL_PINNED;"),
    ("test_vm.cpp", "kernel/vm.cpp", "range check removed",
     "  if (addr >= vm.capacity || n > vm.capacity - addr) return VM_E_RANGE;" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "offline manager keeps calling the backend",
     "  if (vm.offline) return VM_E_OFFLINE;                     // do not stall on a dead link" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "repeated failures never go offline",
     "if (++vm.fail_streak >= VM_OFFLINE_AFTER) vm.offline = true;", ""),
    ("test_vm.cpp", "kernel/vm.cpp", "lost page reported as a plain I/O error",
     "    if (r != BE_OK) return r == BE_E_LOST ? VM_E_LOST : VM_E_OFFLINE;", "    if (r != BE_OK) return VM_E_OFFLINE;"),
    ("test_vm.cpp", "kernel/vm.cpp", "access chunk not clamped at the end of the request",
     "    if (chunk > n) chunk = (uint8_t)n;" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "shrinking the frame set loses dirty data",
     "  for (uint8_t i = n; i < vm.limit; i++) {                 // leaving use: save dirty data first" + NL +
     "    if ((vm.f[i].flags & (FL_VALID | FL_DIRTY)) == (FL_VALID | FL_DIRTY) && !writeback(i)) return VM_E_OFFLINE;" + NL + "  }" + NL, ""),
    ("test_vm.cpp", "kernel/vm.cpp", "partial write re-creates a lost page",
     "slot = fault(vpage, (wr && off == 0 && chunk == VM_PAGE_SIZE) ? wr : 0);", "slot = fault(vpage, wr);"),
    ("test_vm.cpp", "kernel/vm.cpp", "hits are not counted",
     "if (vm.c.hits != 0xFFFFFFFFUL) vm.c.hits++;", ""),
    ("test_vm.cpp", "kernel/vm.cpp", "full-page overwrite still fetches the old page",
     "  if (fill) {", "  if (0) {"),
    ("test_vm.cpp", "kernel/vm.cpp", "partial write skips the fetch (invents the rest of the page)",
     "    } else {" + NL + "      int8_t r = vm.be.read", "    } else if (0) {" + NL + "      int8_t r = vm.be.read"),
    ("test_vm.cpp", "kernel/vm.cpp", "dirty victim's frame reused without write-back",
     "if ((fr->flags & FL_DIRTY) && !writeback((uint8_t)slot)) {", "if (0) {"),
    # ---- link protocol ----
    ("test_link.cpp", "kernel/link.cpp", "CRC polynomial wrong", "^ 0x1021)", "^ 0x1020)"),
    ("test_link.cpp", "kernel/link.cpp", "frame CRC not checked", "if (c != got) {", "if (0) {"),
    ("test_link.cpp", "kernel/link.cpp", "oversize length not rejected", "if (rx->fn == 4 && rx->fb[3] > LINK_MAX_PAYLOAD) { rescan(rx); continue; }", ""),
    ("test_link.cpp", "kernel/link.cpp", "rescan discards the bytes it swallowed", "uint8_t rest = (uint8_t)(rx->fn - i);", "uint8_t rest = 0;"),
    ("test_link.cpp", "kernel/link.cpp", "stalled partial frame never abandoned", "if (c->rx.fn && (uint32_t)(now - last_byte) >= 20) {", "if (0) {"),
    ("test_link.cpp", "kernel/link.cpp", "reply sequence number not checked (stale reply accepted)", "if (c->rx.seq == seq && (c->rx.type == want", "if ((c->rx.type == want"),
    ("test_link.cpp", "kernel/link.cpp", "one attempt too many", "attempt < c->attempts; attempt++", "attempt < c->attempts + 1; attempt++"),
    ("test_link.cpp", "kernel/link.cpp", "retry gets a fresh sequence number (write applied twice)", "    if (attempt) sat(&c->stats.retries);", "    if (attempt) { sat(&c->stats.retries); seq = ++c->seq; fl = link_encode(type, seq, payload, n, frame); }"),
    ("test_link.cpp", "kernel/link.cpp", "write confirmation CRC ignored", "(uint16_t)(c->rx.payload[1] | (c->rx.payload[2] << 8)) != mine", "false"),
    ("test_link.cpp", "kernel/link.cpp", "session change not handled", "if (st == LS_SESSION) {", "if (0) {"),
    ("test_link.cpp", "kernel/link.cpp", "lost page reported as plain I/O error", "return st == LS_LOST ? BE_E_LOST : BE_E_IO;", "return BE_E_IO;"),
    ("test_link.cpp", "kernel/link.cpp", "KEY frames lost while a transaction waits",
     "if (c->rx.type == LT_KEY) { key_frame(c); got", "if (c->rx.type == LT_KEY) { got"),
    ("test_link.cpp", "kernel/link.cpp", "a late reply's payload is queued as keystrokes",
     "if (c->rx.type == LT_KEY) key_frame(c); else sat(&c->stats.late_discarded);", "key_frame(c);"),
    ("test_link.cpp", "kernel/link.cpp", "key queue can overrun",
     "    if (n == c->kt) break;", ""),
    ("test_link.cpp", "kernel/link.cpp", "baud ACK echo not verified",
     "return memcmp(c->rx.payload, p, 4) == 0;", "return true;"),
    ("test_link.cpp", "kernel/link.cpp", "pump work not bounded",
     "while (used < max) {", "while (1) {"),
    ("test_link.cpp", "kernel/link.cpp", "timeout compare not wrap-safe", "if ((uint32_t)(now - t0) >= c->timeout_ms) break;", "if (now >= t0 + c->timeout_ms) break;"),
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
    try:
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return "fail", "timeout (a hang counts as detected)"
    return ("pass" if r.returncode == 0 else "fail"), r.stdout[-200:]


def main():
    def _unlock(func, path, _exc):
        os.chmod(path, stat.S_IWRITE)
        func(path)
    shutil.rmtree(WORK, onerror=_unlock) if WORK.exists() else None
    WORK.mkdir(parents=True)
    survived = 0
    for n, (test, src, desc, old, new) in enumerate(MUTANTS, 1):
        mroot = WORK / f"m{n}"
        shutil.copytree(SRC, mroot)
        p = mroot / src
        os.chmod(p, stat.S_IWRITE)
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
