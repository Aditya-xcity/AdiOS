"""Unit tests for tools/storage_bridge.py (no serial port). Run: python tests/host/test_bridge.py"""
import random
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import storage_bridge as sb  # noqa: E402

# Golden vector, asserted identically in tests/host/test_link.cpp so both ends agree on the wire format.
GOLDEN_HEX = "1e20070301020321a6"


def mem_req(sess, addr, n, data=b""):
    return struct.pack("<HIB", sess, addr, n) + data


def parse1(b):
    out = sb.Parser().feed(b)
    assert len(out) == 1, out
    return out[0]


class Codec(unittest.TestCase):
    def test_crc_check_value(self):
        self.assertEqual(sb.crc16(b"123456789"), 0x29B1)

    def test_golden_frame_matches_firmware(self):
        self.assertEqual(sb.encode(sb.LT_READ, 7, bytes([1, 2, 3])).hex(), GOLDEN_HEX)

    def test_roundtrip_and_noise(self):
        p = sb.Parser()
        f = sb.encode(sb.LT_DATA, 3, b"\x00\x1e\x1e")
        self.assertEqual(p.feed(b"\x00\xff" + f), [(sb.LT_DATA, 3, b"\x00\x1e\x1e")])
        self.assertEqual(p.stray, 2)

    def test_bad_crc_then_good(self):
        p = sb.Parser()
        bad = bytearray(sb.encode(sb.LT_DATA, 1, b"abc"))
        bad[5] ^= 1
        good = sb.encode(sb.LT_DATA, 2, b"x")
        self.assertEqual(p.feed(bytes(bad) + good), [(sb.LT_DATA, 2, b"x")])
        self.assertEqual(p.crc_errors, 1)

    def test_split_delivery(self):
        p = sb.Parser()
        out = []
        for b in sb.encode(sb.LT_PING, 9):
            out += p.feed(bytes([b]))
        self.assertEqual(out, [(sb.LT_PING, 9, b"")])

    def test_oversize_length_rejected(self):
        p = sb.Parser()
        good = sb.encode(sb.LT_PING, 4)
        self.assertEqual(p.feed(bytes([sb.SYNC, 0x10, 1, 200]) + good), [(sb.LT_PING, 4, b"")])

    def test_single_bit_flips_never_accepted(self):
        f = sb.encode(sb.LT_DATA, 3, bytes([5, 6, 7]))
        for i in range(1, len(f)):
            for bit in range(8):
                m = bytearray(f)
                m[i] ^= 1 << bit
                for fr in sb.Parser().feed(bytes(m)):
                    self.assertNotEqual(fr, (sb.LT_DATA, 3, bytes([5, 6, 7])))

    def test_payload_limit(self):
        with self.assertRaises(ValueError):
            sb.encode(sb.LT_DATA, 0, bytes(sb.MAX_PAYLOAD + 1))


class BridgeTests(unittest.TestCase):
    def setUp(self):
        self.b = sb.Bridge(capacity=1024, session=0x1234)

    def call(self, t, seq, p=b""):
        return parse1(self.b.feed(sb.encode(t, seq, p)))

    def test_hello(self):
        t, seq, p = self.call(sb.LT_HELLO, 1, b"\x01")
        self.assertEqual((t, seq), (sb.LT_HELLO_ACK, 1))
        self.assertEqual(struct.unpack("<HIB", p), (0x1234, 1024, 1))

    def test_write_read_roundtrip_and_crc(self):
        data = bytes(range(32))
        t, _, p = self.call(sb.LT_WRITE, 2, mem_req(0x1234, 64, 32, data))
        self.assertEqual((t, p[0]), (sb.LT_WACK, sb.LS_OK))
        self.assertEqual(struct.unpack("<H", p[1:3])[0], sb.crc16(data))
        t, _, p = self.call(sb.LT_READ, 3, mem_req(0x1234, 64, 32))
        self.assertEqual((t, p), (sb.LT_DATA, bytes([sb.LS_OK]) + data))

    def test_unwritten_page_is_lost_not_zero(self):
        _, _, p = self.call(sb.LT_READ, 1, mem_req(0x1234, 0, 4))
        self.assertEqual(p, bytes([sb.LS_LOST]))

    def test_partial_overlap_lost_until_all_pages_written(self):
        self.call(sb.LT_WRITE, 1, mem_req(0x1234, 0, 32, bytes(32)))
        _, _, p = self.call(sb.LT_READ, 2, mem_req(0x1234, 16, 32))      # spans page 0 and unwritten page 1
        self.assertEqual(p, bytes([sb.LS_LOST]))

    def test_range_and_size_checks(self):
        for seq, (addr, n) in enumerate(((1024, 1), (1000, 32), (0, 0), (0, 33), (0xFFFFFFF0, 32)), start=1):
            _, _, p = self.call(sb.LT_READ, seq, mem_req(0x1234, addr, n))
            self.assertEqual(p, bytes([sb.LS_RANGE]), (addr, n))

    def test_wrong_session(self):
        _, _, p = self.call(sb.LT_READ, 1, mem_req(0x9999, 0, 4))
        self.assertEqual(p, bytes([sb.LS_SESSION]))

    def test_short_or_mismatched_payload(self):
        self.assertEqual(self.call(sb.LT_READ, 1, b"\x00")[2], bytes([sb.LS_BAD]))
        self.assertEqual(self.call(sb.LT_WRITE, 2, mem_req(0x1234, 0, 8, b"abc"))[2], bytes([sb.LS_BAD]))
        self.assertEqual(self.b.writes_applied, 0)

    def test_retry_is_replayed_not_reapplied(self):
        req = sb.encode(sb.LT_WRITE, 4, mem_req(0x1234, 0, 4, b"abcd"))
        r1 = self.b.feed(req)
        self.b.mem[0:4] = b"zzzz"                                          # state changed in between
        r2 = self.b.feed(req)                                              # the device retried
        self.assertEqual(r1, r2)
        self.assertEqual(self.b.writes_applied, 1)
        self.assertEqual(bytes(self.b.mem[0:4]), b"zzzz")                  # NOT overwritten by the duplicate

    def test_new_seq_same_content_is_applied(self):
        for seq in (1, 2):
            self.call(sb.LT_WRITE, seq, mem_req(0x1234, 0, 4, b"abcd"))
        self.assertEqual(self.b.writes_applied, 2)

    def test_restart_changes_session_and_forgets(self):
        self.call(sb.LT_WRITE, 1, mem_req(0x1234, 0, 4, b"abcd"))
        self.b.restart()
        self.assertNotEqual(self.b.session, 0x1234)
        _, _, p = self.call(sb.LT_READ, 2, mem_req(0x1234, 0, 4))
        self.assertEqual(p, bytes([sb.LS_SESSION]))
        _, _, p = self.call(sb.LT_HELLO, 3, b"\x01")
        sess = struct.unpack("<H", p[:2])[0]
        _, _, p = self.call(sb.LT_READ, 4, mem_req(sess, 0, 4))
        self.assertEqual(p, bytes([sb.LS_LOST]))                           # data did not survive the restart

    def test_unknown_type_and_ping(self):
        self.assertEqual(self.call(0x55, 1)[0], sb.LT_ERR)
        self.assertEqual(self.call(sb.LT_PING, 2)[0], sb.LT_PONG)

    def test_stream_fuzz_matches_shadow(self):
        rng = random.Random(7)
        shadow = {}
        seq = 0
        for _ in range(2000):
            seq = (seq + 1) & 0xFF
            page = rng.randrange(0, 32)
            addr = page * 32
            if rng.random() < 0.5:
                data = bytes(rng.randrange(256) for _ in range(32))
                _, _, p = self.call(sb.LT_WRITE, seq, mem_req(0x1234, addr, 32, data))
                self.assertEqual(p[0], sb.LS_OK)
                shadow[page] = data
            else:
                _, _, p = self.call(sb.LT_READ, seq, mem_req(0x1234, addr, 32))
                expect = bytes([sb.LS_OK]) + shadow[page] if page in shadow else bytes([sb.LS_LOST])
                self.assertEqual(p, expect)

    def test_garbage_between_requests(self):
        # noise that looks like the start of a long frame holds the real frame back until the line goes idle
        r = self.b.feed(b"\x00\x1e\x1e\xff" + sb.encode(sb.LT_PING, 1))
        for _ in range(8):
            if r:
                break
            r = self.b.idle()
        self.assertEqual(parse1(r)[0], sb.LT_PONG)

    def test_baud_request_is_acked_and_recorded(self):
        t, _, p = self.call(sb.LT_BAUD, 1, struct.pack("<I", 250000))
        self.assertEqual((t, p), (sb.LT_BAUD_ACK, struct.pack("<I", 250000)))
        self.assertEqual(self.b.pending_baud, 250000)
        self.assertEqual(self.call(sb.LT_BAUD, 2, b"")[0], sb.LT_ERR)      # malformed

    def test_replay_cache_needs_same_body_not_only_same_seq(self):
        # after an Arduino reset the sequence numbers restart: a different request with an old (type, seq) must not get the old answer
        self.call(sb.LT_WRITE, 5, mem_req(0x1234, 0, 4, b""))
        self.call(sb.LT_WRITE, 6, mem_req(0x1234, 0, 4, b"				"))
        self.call(sb.LT_HELLO, 7, b"")
        _, _, p = self.call(sb.LT_READ, 5, mem_req(0x1234, 0, 4))
        self.assertEqual(p, bytes([sb.LS_OK, 9, 9, 9, 9]))
        _, _, p2 = self.call(sb.LT_READ, 5, mem_req(0x1234, 64, 4))           # same type and seq, different address (page never written)
        self.assertEqual(p2[0], sb.LS_LOST)

    def test_demux_separates_text_and_frames(self):
        d = sb.Demux()
        f = sb.encode(sb.LT_PING, 3)
        text, frames = d.feed(b"hello " + f[:3])
        self.assertEqual((text, frames), (b"hello ", []))
        text, frames = d.feed(f[3:] + b" world")
        self.assertEqual(text, b" world")
        self.assertEqual([(t, s) for t, s, _ in frames], [(sb.LT_PING, 3)])
        bad = bytearray(sb.encode(sb.LT_PING, 4)); bad[-1] ^= 1
        text, frames = d.feed(bytes(bad) + b"ok")
        self.assertEqual(frames, [])
        self.assertTrue(d.crc_errors == 1 and text.endswith(b"ok"))           # corrupt frame dropped, later text intact
        text, frames = d.feed(b"0")                                    # stalled partial frame
        self.assertEqual((text, frames), (b"", []))
        text, frames = d.idle()
        self.assertEqual(frames, [])
        text, frames = d.feed(f)
        self.assertEqual(len(frames), 1)

    def test_load_image_marks_pages_present_and_checks_bounds(self):
        self.b.load_image(0x100, bytes(range(1, 50)))
        _, _, p = self.call(sb.LT_READ, 1, mem_req(0x1234, 0x100, 32))
        self.assertEqual(p, bytes([sb.LS_OK]) + bytes(range(1, 33)))
        _, _, p = self.call(sb.LT_READ, 2, mem_req(0x1234, 0x120, 32))          # second page (partly image, rest zero)
        self.assertEqual(p[0], sb.LS_OK)
        _, _, p = self.call(sb.LT_READ, 3, mem_req(0x1234, 0x300, 32))          # untouched page stays unwritten
        self.assertEqual(p, bytes([sb.LS_LOST]))
        with self.assertRaises(ValueError):
            self.b.load_image(self.b.capacity - 2, b"abcd")


class FakeSerial:
    """Just enough of a serial port for HostLink: bytes arrive in chunks, one chunk per read."""
    def __init__(self):
        self.rx, self.tx, self.baudrate = [], bytearray(), 250000

    @property
    def in_waiting(self):
        return len(self.rx[0]) if self.rx else 0

    def read(self, n):
        return self.rx.pop(0) if self.rx else b""

    def write(self, d):
        self.tx += d

    def flush(self):
        pass


class HostLinkFramingTest(unittest.TestCase):
    """A frame that reaches the PC in several reads must not be abandoned: only 20 ms of silence does that."""

    def setUp(self):
        import hostlink
        self.hl = hostlink
        self.ser = FakeSerial()
        self.now = [100.0]
        self.link = hostlink.HostLink(self.ser, sb.Bridge())
        self.link.clock = lambda: self.now[0]
        self.link.rx_at = self.now[0]
        self.link.linked = True
        self.link.switched_at = self.link.last_frame = self.now[0]

    def step(self, dt, chunk=None):
        self.now[0] += dt
        if chunk is not None:
            self.ser.rx.append(chunk)
        return self.link.poll()

    def test_split_frame_with_short_gaps_is_delivered_not_spilled_as_text(self):
        payload = bytes(32)                                           # a zero-filled page: the worst case for the garbage heuristic
        f = sb.encode(sb.LT_WRITE, 7, struct.pack("<HHB", 0x1234, 64, 32) + payload)
        text = b""
        for i in range(0, len(f), 9):
            text += self.step(0.001, f[i:i + 9])
            for _ in range(5):                                        # empty polls between the chunks (a 1 ms poll loop)
                text += self.step(0.001)
        self.assertEqual(text, b"")
        self.assertEqual(self.link.frames_seen, 1)
        self.assertTrue(self.link.linked and self.link.reverts == 0)
        self.assertTrue(self.ser.tx)                                  # the bridge answered

    def test_stalled_partial_frame_is_abandoned_after_20ms(self):
        f = sb.encode(sb.LT_PING, 1)
        self.step(0.001, f[:3])
        self.step(0.015)
        self.assertEqual(self.link.demux.dropped, 0)                  # 15 ms: still waiting for the rest
        self.step(0.010)
        self.assertEqual(self.link.demux.dropped, 1)                  # 25 ms: abandoned
        self.step(0.001, f)
        self.assertEqual(self.link.frames_seen, 1)                    # and the next frame is parsed normally


if __name__ == "__main__":
    unittest.main(verbosity=1)
