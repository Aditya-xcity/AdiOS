"""Serial link qualification (host side). Needs the standalone spike on the board:

    python tools\\upload.py --sketch linktest
    python tools\\linktest.py --baud 115200 --mb 1 --out build\\linktest_115200.json
    python tools\\upload.py            # restore production firmware afterwards, then run tools\\test.py

The Arduino is the device under test; the PC only generates traffic and checks what comes back.
Natural errors (no injection) are what the qualification gate counts. Fault injection runs in a
separate phase and only proves that detection/resync work.
"""
import argparse
import json
import random
import statistics
import struct
import sys
import time

import serial

from _common import DEFAULT_PORT, ROOT, require_port

SYNC = 0x1E
T_ECHO, T_STATS, T_RESET, T_SETBAUD, T_LCDLOAD, T_SINK, T_SOURCE, T_KEY, T_PING = range(1, 10)
R_ECHO, R_STATS, R_RESET, R_SETBAUD, R_LCDLOAD, R_SOURCE, R_SOURCE_DONE, R_PING = (
    0x81, 0x82, 0x83, 0x84, 0x85, 0x87, 0x88, 0x89)
MAXP = 48
STAT_NAMES = ("rx_bytes", "frames_ok", "crc_err", "hw_overrun", "frame_err", "ring_drops",
              "stray_bytes", "partial_timeouts", "tx_frames", "keys", "lcd_writes")

_TABLE = []
for _i in range(256):
    _c = _i << 8
    for _ in range(8):
        _c = ((_c << 1) ^ 0x1021) & 0xFFFF if _c & 0x8000 else (_c << 1) & 0xFFFF
    _TABLE.append(_c)


def crc16(data, c=0xFFFF):
    for b in data:
        c = ((c << 8) & 0xFFFF) ^ _TABLE[((c >> 8) ^ b) & 0xFF]
    return c


def frame(ftype, seq, payload=b""):
    body = bytes([ftype, seq & 0xFF, len(payload)]) + payload
    return bytes([SYNC]) + body + struct.pack("<H", crc16(body))


class Link:
    def __init__(self, port, baud):
        self.ser = serial.Serial(port, baud, timeout=0)
        self.rx = bytearray()
        self.host_crc_err = 0
        self.host_stray = 0

    def write(self, data):
        self.ser.write(data)

    def drain(self, quiet=0.05):
        end = time.perf_counter() + quiet
        while time.perf_counter() < end:
            d = self.ser.read(4096)
            if d:
                end = time.perf_counter() + quiet
        self.rx.clear()

    def read_frame(self, timeout=1.0):
        """Next valid frame as (type, seq, payload), or None on timeout."""
        end = time.perf_counter() + timeout
        while True:
            # parse what we have
            while True:
                try:
                    i = self.rx.index(SYNC)
                except ValueError:
                    self.host_stray += len(self.rx)
                    self.rx.clear()
                    break
                if i:
                    self.host_stray += i
                    del self.rx[:i]
                if len(self.rx) < 4:
                    break
                n = self.rx[3]
                if n > MAXP:
                    del self.rx[:1]
                    continue
                total = 4 + n + 2
                if len(self.rx) < total:
                    break
                body = bytes(self.rx[1:4 + n])
                crc = self.rx[4 + n] | (self.rx[5 + n] << 8)
                if crc16(body) == crc:
                    del self.rx[:total]
                    return body[0], body[1], body[3:]
                self.host_crc_err += 1
                del self.rx[:1]
            if time.perf_counter() >= end:
                return None
            d = self.ser.read(max(1, self.ser.in_waiting))
            if d:
                self.rx += d
            else:
                time.sleep(0.0002)

    def txn(self, ftype, seq, payload=b"", want=None, timeout=1.0):
        self.write(frame(ftype, seq, payload))
        r = self.read_frame(timeout)
        if r is None or (want is not None and r[0] != want):
            return None
        return r

    def stats(self):
        r = self.txn(T_STATS, 0xF0, want=R_STATS, timeout=1.0)
        if not r:
            return None
        vals = struct.unpack("<11I", r[2][:44])
        d = dict(zip(STAT_NAMES, vals))
        d["lcd_present"] = r[2][44]
        return d

    def reset_stats(self):
        return self.txn(T_RESET, 0xF1, want=R_RESET) is not None

    def lcd_load(self, mode):
        return self.txn(T_LCDLOAD, 0xF2, bytes([mode]), want=R_LCDLOAD) is not None


def pct(v, p):
    s = sorted(v)
    return s[min(len(s) - 1, int(len(s) * p))]


def lat_summary(lat):
    if not lat:
        return {}
    return {"min_ms": round(min(lat), 2), "median_ms": round(statistics.median(lat), 2),
            "p95_ms": round(pct(lat, 0.95), 2), "p99_ms": round(pct(lat, 0.99), 2),
            "max_ms": round(max(lat), 2)}


# ----------------------------------------------------------------------------------- phases
def phase_echo(L, n, plen, lcd_mode, key_every, seed=1, label=""):
    """One outstanding request at a time (the production design). Natural errors only."""
    L.reset_stats()
    L.lcd_load(lcd_mode)
    rng = random.Random(seed)
    c = dict(sent=0, ok=0, corrupt_undetected=0, missing=0, duplicate=0, unexpected=0, wrong_type=0, late=0)
    lat = []
    prev_seq = None
    timed_out = set()                                   # seqs whose reply did not arrive in time
    t_start = time.perf_counter()
    for i in range(n):
        seq = i & 0xFF
        payload = rng.randbytes(plen)
        t0 = time.perf_counter()
        L.write(frame(T_ECHO, seq, payload))
        c["sent"] += 1
        if key_every and i % key_every == 0:
            L.write(frame(T_KEY, 0, bytes([rng.randrange(32, 127)])))   # one key frame while a request is outstanding
        r = L.read_frame(1.0)
        while r is not None and r[0] == R_ECHO and r[1] in timed_out and r[1] != seq:
            c["late"] += 1                                       # reply to an earlier request that timed out
            timed_out.discard(r[1])
            r = L.read_frame(max(0.001, 1.0 - (time.perf_counter() - t0)))
        t1 = time.perf_counter()
        if r is None:
            c["missing"] += 1
            timed_out.add(seq)
            continue
        if r[0] != R_ECHO:
            c["wrong_type"] += 1
        elif r[1] != seq:
            c["duplicate" if r[1] == prev_seq else "unexpected"] += 1
        elif r[2] != payload:
            c["corrupt_undetected"] += 1                              # valid CRC, wrong bytes
        else:
            c["ok"] += 1
            lat.append((t1 - t0) * 1000)
            prev_seq = seq
    dt = time.perf_counter() - t_start
    st = L.stats()
    L.lcd_load(0)
    wire = c["sent"] * (6 + plen) + c["ok"] * (6 + plen)
    return {"label": label, "frames": n, "payload": plen, "lcd_mode": lcd_mode, "key_every": key_every,
            "counts": c, "seconds": round(dt, 1),
            "payload_bytes_each_way": c["ok"] * plen,
            "throughput_payload_Bps_total": round(2 * c["ok"] * plen / dt),
            "wire_utilisation_pct": round(100 * wire * 10 / dt / L.ser.baudrate, 1),
            "latency": lat_summary(lat), "arduino": st,
            "host_crc_err": L.host_crc_err, "host_stray": L.host_stray}


def phase_stream(L, n, plen, window, lcd_mode, seed=2):
    """`window` requests in flight without waiting: deliberately violates the one-outstanding rule."""
    L.reset_stats()
    L.lcd_load(lcd_mode)
    rng = random.Random(seed)
    sent_ok = 0
    ok = missing = corrupt = 0
    t0 = time.perf_counter()
    i = 0
    while i < n:
        batch = {}
        for _ in range(min(window, n - i)):
            seq = i & 0xFF
            payload = rng.randbytes(plen)
            batch[seq] = payload
            L.write(frame(T_ECHO, seq, payload))
            i += 1
        got = {}
        deadline = time.perf_counter() + 1.0
        while len(got) < len(batch) and time.perf_counter() < deadline:
            r = L.read_frame(max(0.001, deadline - time.perf_counter()))
            if r and r[0] == R_ECHO:
                got[r[1]] = r[2]
        for seq, payload in batch.items():
            if seq not in got:
                missing += 1
            elif got[seq] != payload:
                corrupt += 1
            else:
                ok += 1
        if len(got) < len(batch):
            L.drain(0.1)
    dt = time.perf_counter() - t0
    st = L.stats()
    L.lcd_load(0)
    return {"window": window, "frames": n, "lcd_mode": lcd_mode, "ok": ok, "missing": missing,
            "corrupt_undetected": corrupt, "seconds": round(dt, 1), "arduino": st}


def phase_sink(L, n, plen, lcd_mode, seed=3):
    """Host streams n frames with no replies. Shows what the 64-byte ring can absorb."""
    L.reset_stats()
    L.lcd_load(lcd_mode)
    rng = random.Random(seed)
    t0 = time.perf_counter()
    for i in range(n):
        L.write(frame(T_SINK, i & 0xFF, rng.randbytes(plen)))
    L.ser.flush()
    time.sleep(0.3)
    dt = time.perf_counter() - t0
    st = L.stats()
    L.lcd_load(0)
    got = (st["frames_ok"] - 3) if st else None          # minus the RESET, LCDLOAD and STATS frames
    return {"frames": n, "payload": plen, "lcd_mode": lcd_mode, "received_by_firmware": got,
            "lost": (n - got) if got is not None else None, "seconds": round(dt, 2), "arduino": st}


def phase_source(L, n, plen):
    """Arduino streams n frames back to back; the host verifies order and payload of each."""
    L.reset_stats()
    base_crc = L.host_crc_err
    L.write(frame(T_SOURCE, 0x55, struct.pack("<HB", n, plen)))
    got = bad = 0
    t0 = time.perf_counter()
    done = False
    deadline = t0 + 30 + n * 0.01
    while time.perf_counter() < deadline:
        r = L.read_frame(1.0)
        if r is None:
            break
        if r[0] == R_SOURCE_DONE:
            done = True
            break
        if r[0] == R_SOURCE:
            want = bytes((got * 7 + k) & 0xFF for k in range(plen))
            if r[1] != (got & 0xFF) or r[2] != want:
                bad += 1
            got += 1
    dt = time.perf_counter() - t0
    return {"frames_requested": n, "payload": plen, "done_marker": done, "frames_received": got,
            "bad_or_out_of_order": bad, "seconds": round(dt, 2), "host_crc_err": L.host_crc_err - base_crc}


def phase_fault(L):
    """Fault injection: proves detection and re-sync, not link quality."""
    out = {}
    rng = random.Random(9)
    L.lcd_load(0)

    def echo_ok(seq=0x10, plen=24):
        p = rng.randbytes(plen)
        r = L.txn(T_ECHO, seq, p, want=R_ECHO, timeout=0.5)
        return bool(r and r[1] == seq and r[2] == p)

    L.reset_stats()
    detected = followed_ok = 0
    for _ in range(20):                                    # a: one flipped payload bit
        f = bytearray(frame(T_ECHO, 0x20, rng.randbytes(24)))
        f[8] ^= 0x04
        L.write(bytes(f))
        if L.read_frame(0.25) is None:
            detected += 1
        followed_ok += echo_ok()
    st = L.stats()
    out["bit_flip"] = {"injected": 20, "no_echo_for_corrupt": detected, "next_frame_ok": followed_ok,
                       "firmware_crc_err": st["crc_err"]}

    L.reset_stats()
    ok = 0
    for i in range(50):                                    # b: stray non-sync bytes between frames
        L.write(bytes([0x03, 0x0D, 0x1B, 0x15]))
        ok += echo_ok(0x30 + (i & 0x0F))
    st = L.stats()
    out["stray_bytes"] = {"injected_bytes": 200, "echoes_ok_of_50": ok, "firmware_stray": st["stray_bytes"]}

    L.reset_stats()
    ok = 0
    for i in range(20):                                    # c: stray SYNC byte right before a valid frame
        p = rng.randbytes(24)
        L.write(bytes([SYNC]) + frame(T_ECHO, 0x40 + i, p))
        r = L.read_frame(0.5)
        ok += bool(r and r[0] == R_ECHO and r[2] == p)
        L.drain(0.03)
    st = L.stats()
    out["stray_sync_before_frame"] = {"injected": 20, "recovered_echoes": ok, "firmware_crc_err": st["crc_err"]}

    L.reset_stats()
    ok = 0
    for i in range(20):                                    # d: truncated frame then silence
        f = frame(T_ECHO, 0x60 + i, rng.randbytes(24))
        L.write(f[:9])
        time.sleep(0.06)
        ok += echo_ok(0x70 + i)
    st = L.stats()
    out["truncated_frame"] = {"injected": 20, "next_frame_ok": ok, "firmware_timeouts": st["partial_timeouts"]}

    L.reset_stats()
    ok = 0
    for i in range(20):                                    # e: header announcing an impossible length
        L.write(bytes([SYNC, T_ECHO, 0x80 + i, 0xFF]))
        ok += echo_ok(0x90 + i)
    out["bad_length_header"] = {"injected": 20, "next_frame_ok": ok}
    return out


# ------------------------------------------------------------------------------------- control
def switch_baud(L, rate):
    r = L.txn(T_SETBAUD, 0x77, struct.pack("<I", rate), want=R_SETBAUD, timeout=0.5)
    if not r:
        return False
    time.sleep(0.05)
    L.ser.baudrate = rate
    L.ser.reset_input_buffer()
    L.rx.clear()
    if L.txn(T_PING, 0x78, want=R_PING, timeout=0.5):
        return True
    L.ser.baudrate = 9600                                  # firmware reverts after 2 s of silence
    time.sleep(2.3)
    L.drain(0.2)
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--mb", type=float, default=1.0, help="payload megabytes EACH WAY for the main run")
    ap.add_argument("--plen", type=int, default=32, help="payload bytes per frame (32 = page size candidate)")
    ap.add_argument("--others", type=int, default=0, help="frames per secondary phase (default by baud)")
    ap.add_argument("--out", default=str(ROOT / "build" / "linktest.json"))
    ap.add_argument("--main-only", action="store_true", help="only the 1 MB qualification run (for replicates)")
    a = ap.parse_args()
    a.port = require_port(a.port)
    others = a.others or (2000 if a.baud >= 115200 else 200)

    L = Link(a.port, 9600)
    time.sleep(2.4)                                        # port open resets the Uno; wait for the spike to boot
    L.drain(0.2)
    if not L.txn(T_PING, 1, want=R_PING):
        sys.exit("spike firmware not answering at 9600: upload it with tools\\upload.py --sketch linktest")
    if a.baud != 9600 and not switch_baud(L, a.baud):
        sys.exit(f"baud switch to {a.baud} FAILED (firmware reverted to 9600): the rate does not even handshake")
    print(f"link at {a.baud} baud, LCD present: {L.stats()['lcd_present']}", flush=True)

    res = {"baud": a.baud, "payload": a.plen, "started": time.strftime("%Y-%m-%d %H:%M:%S")}
    n_main = int(a.mb * 1024 * 1024 / a.plen)
    print(f"main run: {n_main} echo frames ({a.mb} MB each way), LCD heavy, key frame every 4th request", flush=True)
    res["main"] = phase_echo(L, n_main, a.plen, 2, 4, label="main qualification run")
    print(json.dumps({k: res["main"][k] for k in ("counts", "seconds", "latency", "arduino")}), flush=True)

    if a.main_only:
        res["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
        import os
        os.makedirs(os.path.dirname(a.out), exist_ok=True)
        json.dump(res, open(a.out, "w"), indent=1)
        m, c, ar = res["main"], res["main"]["counts"], res["main"]["arduino"]
        print(f"\n== {a.baud} baud main run (replicate) ==\n{c}\nfirmware: " + ", ".join(f"{k} {ar[k]}" for k in ("crc_err", "hw_overrun", "frame_err", "ring_drops", "stray_bytes", "partial_timeouts")) + f"\nlatency {m['latency']}  {m['seconds']} s")
        return
    res["baselines"] = [phase_echo(L, others, a.plen, m, k, label=lbl)
                        for lbl, m, k in (("lcd off, no keys", 0, 0), ("lcd light", 1, 0),
                                          ("lcd heavy", 2, 0), ("lcd heavy + keys", 2, 2))]
    res["stream"] = [phase_stream(L, others, a.plen, w, 2) for w in (1, 2, 4, 8)]
    res["sink"] = [phase_sink(L, 500, a.plen, m) for m in (0, 2)]
    res["source"] = phase_source(L, 1000 if a.baud >= 115200 else 100, a.plen)
    res["fault_injection"] = phase_fault(L)
    res["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")

    import os
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w") as f:
        json.dump(res, f, indent=1)
    m = res["main"]
    c = m["counts"]
    ar = m["arduino"]
    print(f"\n== {a.baud} baud main run ==")
    print(f"frames {m['frames']}  ok {c['ok']}  missing {c['missing']}  duplicate {c['duplicate']}  "
          f"undetected-corrupt {c['corrupt_undetected']}  unexpected {c['unexpected']}")
    print(f"firmware: crc_err {ar['crc_err']}  hw_overrun {ar['hw_overrun']}  frame_err {ar['frame_err']}  "
          f"ring_drops {ar['ring_drops']}  stray {ar['stray_bytes']}  partial_timeouts {ar['partial_timeouts']}  "
          f"lcd_writes {ar['lcd_writes']}")
    print(f"latency {m['latency']}  throughput {m['throughput_payload_Bps_total']} B/s payload, "
          f"wire utilisation {m['wire_utilisation_pct']}%")
    print("saved", a.out)


if __name__ == "__main__":
    main()
