"""Turn build/linktest_*.json (from tools/linktest.py) into the markdown tables used in
docs/LINK_QUALIFICATION.md.   python tools\\linktest_report.py [build\\linktest_9600.json ...]"""
import glob
import json
import sys

from _common import ROOT


def main():
    files = sys.argv[1:] or sorted(glob.glob(str(ROOT / "build" / "linktest_[0-9]*.json")),
                                   key=lambda p: int(p.split("_")[-1].split(".")[0]))
    runs = [json.load(open(f)) for f in files]

    print("### Qualification run (one request outstanding, LCD heavy, key frame on every 4th request)\n")
    print("| Baud | Frames (payload MB each way) | OK | Missing | Duplicate / late | Undetected corrupt | CRC errors | HW overrun | Frame errors | Ring drops | Stray bytes | Partial timeouts | Time |")
    print("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for r in runs:
        m, c, a = r["main"], r["main"]["counts"], r["main"]["arduino"]
        mb = m["payload_bytes_each_way"] / 1048576
        print(f"| {r['baud']} | {m['frames']} ({mb:.3f}) | {c['ok']} | {c['missing']} | {c['duplicate']} / {c.get('late', 'n/a')} | "
              f"{c['corrupt_undetected']} | {a['crc_err']} | {a['hw_overrun']} | {a['frame_err']} | {a['ring_drops']} | "
              f"{a['stray_bytes']} | {a['partial_timeouts']} | {m['seconds']} s |")

    print("\n### Latency (ms) and throughput, main run\n")
    print("| Baud | min | median | p95 | p99 | max | Payload throughput (both ways) | Wire utilisation |")
    print("|---|---|---|---|---|---|---|---|")
    for r in runs:
        m, l = r["main"], r["main"]["latency"]
        print(f"| {r['baud']} | {l['min_ms']} | {l['median_ms']} | {l['p95_ms']} | {l['p99_ms']} | {l['max_ms']} | "
              f"{m['throughput_payload_Bps_total']} B/s | {m['wire_utilisation_pct']}% |")

    print("\n### Effect of LCD load and key frames (median / p99 / max latency in ms, failures)\n")
    print("| Baud | Condition | median | p99 | max | missing+corrupt |")
    print("|---|---|---|---|---|---|")
    for r in runs:
        for b in r["baselines"]:
            l, c = b["latency"], b["counts"]
            print(f"| {r['baud']} | {b['label']} | {l.get('median_ms')} | {l.get('p99_ms')} | {l.get('max_ms')} | "
                  f"{c['missing'] + c['corrupt_undetected']} |")

    print("\n### Deliberately violating the one-outstanding-request rule (window of requests in flight, LCD heavy)\n")
    print("| Baud | Window | Frames | OK | Missing | Corrupt | HW overrun | Ring drops |")
    print("|---|---|---|---|---|---|---|---|")
    for r in runs:
        for s in r["stream"]:
            a = s["arduino"]
            print(f"| {r['baud']} | {s['window']} | {s['frames']} | {s['ok']} | {s['missing']} | {s['corrupt_undetected']} | "
                  f"{a['hw_overrun']} | {a['ring_drops']} |")

    print("\n### Host streams 500 frames with no replies (SINK)\n")
    print("| Baud | LCD load | Sent | Received by firmware | Lost | HW overrun | Ring drops | CRC errors |")
    print("|---|---|---|---|---|---|---|---|")
    for r in runs:
        for s in r["sink"]:
            a = s["arduino"]
            print(f"| {r['baud']} | {['off','light','heavy'][s['lcd_mode']]} | {s['frames']} | {s['received_by_firmware']} | "
                  f"{s['lost']} | {a['hw_overrun']} | {a['ring_drops']} | {a['crc_err']} |")

    print("\n### Arduino streams frames to the host (SOURCE)\n")
    print("| Baud | Frames requested | Received | Bad / out of order | Done marker | Seconds | Host CRC errors |")
    print("|---|---|---|---|---|---|---|")
    for r in runs:
        s = r["source"]
        print(f"| {r['baud']} | {s['frames_requested']} | {s.get('frames_received', 'n/a (old metric)')} | {s.get('bad_or_out_of_order', 'n/a')} | "
              f"{s['done_marker']} | {s['seconds']} | {s['host_crc_err']} |")

    print("\n### Fault injection (detection and re-sync)\n")
    for r in runs:
        print(f"{r['baud']} baud: " + json.dumps(r["fault_injection"]))


if __name__ == "__main__":
    main()
