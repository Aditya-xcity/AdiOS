"""Host side of the AdiOS external-memory link (phase 3 preparation; NOT yet connected to the firmware).

The laptop acts only as a raw byte store: the Arduino decides what to read and write. This module holds
the protocol logic as pure functions/classes so it can be unit-tested without a serial port
(tests/host/test_bridge.py). A serial front-end (`serve`) is provided but is only exercised once the
device-side transport exists (phase 3a).

Frame: 0x1E | type | seq | len | payload | crc16-CCITT-FALSE(type|seq|len|payload) little-endian.
Rules: stateless per request except for (a) a session id that changes whenever the bridge restarts,
(b) a one-entry reply cache so a retried request is answered again but never applied twice,
(c) a per-page 'present' map: a page never written in this session is reported LOST, not as zeros.
"""
import random
import struct

SYNC = 0x1E
MAX_PAYLOAD = 40
PAGE = 32
LT_HELLO, LT_BAUD, LT_READ, LT_WRITE, LT_PING, LT_KEY = 0x10, 0x11, 0x20, 0x21, 0x30, 0x40
LT_HELLO_ACK, LT_BAUD_ACK, LT_DATA, LT_WACK, LT_PONG, LT_ERR = 0x90, 0x91, 0xA0, 0xA1, 0xB0, 0xFF
LS_OK, LS_RANGE, LS_LOST, LS_SESSION, LS_BAD = 0, 1, 2, 3, 4


def crc16(data, crc=0xFFFF):
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def encode(ftype, seq, payload=b""):
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    body = bytes([ftype, seq & 0xFF, len(payload)]) + bytes(payload)
    return bytes([SYNC]) + body + struct.pack("<H", crc16(body))


class Parser:
    """Incremental frame parser with the same resynchronisation rule as the firmware: after a bad
    frame, drop one byte and re-scan the rest."""

    def __init__(self):
        self.buf = bytearray()
        self.crc_errors = 0
        self.stray = 0

    def feed(self, data):
        self.buf += data
        out = []
        while True:
            while self.buf and self.buf[0] != SYNC:
                del self.buf[0]
                self.stray += 1
            if len(self.buf) < 4:
                break
            n = self.buf[3]
            if n > MAX_PAYLOAD:
                del self.buf[0]
                self.stray += 1
                continue
            total = 4 + n + 2
            if len(self.buf) < total:
                break
            body = bytes(self.buf[1:4 + n])
            if crc16(body) != struct.unpack("<H", self.buf[4 + n:total])[0]:
                self.crc_errors += 1
                del self.buf[0]
                continue
            out.append((body[0], body[1], bytes(body[3:])))
            del self.buf[:total]
        return out


    def idle(self):
        """Call after ~20 ms of line silence. A frame still incomplete then is abandoned (its first byte is
        dropped and the rest re-scanned), exactly like link_rx_timeout() in the firmware, so noise that
        looks like a long frame header cannot hold back a real frame."""
        if not self.buf:
            return []
        del self.buf[0]
        self.stray += 1
        return self.feed(b"")


class Demux:
    """Splits the Arduino's output into console TEXT and frames. The firmware never emits 0x1E in text, so a
    frame start is unambiguous. A bad frame is abandoned one byte at a time (like Parser); abandoned bytes
    are dropped, not shown. A frame stalled for `idle()` is abandoned the same way."""

    def __init__(self):
        self.buf = bytearray()
        self.crc_errors = 0
        self.dropped = 0

    def feed(self, data):
        self.buf += data
        text = bytearray()
        frames = []
        while self.buf:
            if self.buf[0] != SYNC:
                k = self.buf.find(bytes([SYNC]))
                k = len(self.buf) if k < 0 else k
                text += self.buf[:k]
                del self.buf[:k]
                continue
            if len(self.buf) < 4:
                break
            n = self.buf[3]
            if n > MAX_PAYLOAD:
                del self.buf[0]
                self.dropped += 1
                continue
            total = 4 + n + 2
            if len(self.buf) < total:
                break
            body = bytes(self.buf[1:4 + n])
            if crc16(body) != struct.unpack("<H", self.buf[4 + n:total])[0]:
                self.crc_errors += 1
                del self.buf[0]
                self.dropped += 1
                continue
            frames.append((body[0], body[1], bytes(body[3:])))
            del self.buf[:total]
        return bytes(text), frames

    def idle(self):
        if not self.buf or self.buf[0] != SYNC:
            return b"", []
        del self.buf[0]
        self.dropped += 1
        return self.feed(b"")


class Bridge:
    def __init__(self, capacity=65536, session=None, rng=None):
        self.capacity = capacity
        self.mem = bytearray(capacity)
        self.present = bytearray((capacity + PAGE - 1) // PAGE)
        self.session = (session if session is not None else (rng or random).randrange(1, 65536)) & 0xFFFF
        self.last = None            # (type, seq, reply_frame)
        self.writes_applied = 0
        self.parser = Parser()
        self.pending_baud = None

    def load_image(self, addr, data):
        """Preloads bytes (a program image) into the store, as if they had been written: touched pages become present.
        The Arduino still decides what to do with them; this only prepares the peripheral's contents."""
        if addr < 0 or addr + len(data) > self.capacity:
            raise ValueError("image does not fit in the bridge memory")
        self.mem[addr:addr + len(data)] = data
        for pg in range(addr // PAGE, (addr + len(data) - 1) // PAGE + 1):
            self.present[pg] = 1

    def restart(self, session=None):
        """Simulates the bridge process being restarted: memory contents are gone."""
        self.__init__(self.capacity, (self.session + 1) & 0xFFFF if session is None else session)

    def handle(self, ftype, seq, p):
        if ftype in (LT_HELLO, LT_BAUD):
            self.last = None                          # a new conversation: sequence numbers restart, old replies are void
        if self.last and self.last[0] == ftype and self.last[1] == seq and self.last[3] == bytes(p):
            return self.last[2]                       # retry (same type, sequence AND body): replay, never re-apply
        if ftype == LT_BAUD:
            if len(p) != 4:
                r = encode(LT_ERR, seq, bytes([LS_BAD]))
            else:
                self.pending_baud = struct.unpack("<I", p)[0]
                r = encode(LT_BAUD_ACK, seq, bytes(p))                 # echoes the rate; applied by the serial front-end
        elif ftype == LT_HELLO:
            r = encode(LT_HELLO_ACK, seq, struct.pack("<HIB", self.session, self.capacity, 1))
        elif ftype == LT_PING:
            r = encode(LT_PONG, seq, b"")
        elif ftype in (LT_READ, LT_WRITE):
            rtype = LT_DATA if ftype == LT_READ else LT_WACK
            r = encode(rtype, seq, self._mem_op(ftype, p))
        else:
            r = encode(LT_ERR, seq, bytes([LS_BAD]))
        self.last = (ftype, seq, r, bytes(p))
        return r

    def _mem_op(self, ftype, p):
        if len(p) < 7:
            return bytes([LS_BAD])
        sess, addr, n = struct.unpack("<HIB", p[:7])
        if sess != self.session:
            return bytes([LS_SESSION])
        if n == 0 or n > PAGE or addr + n > self.capacity:
            return bytes([LS_RANGE])
        first, last = addr // PAGE, (addr + n - 1) // PAGE
        if ftype == LT_READ:
            if not all(self.present[first:last + 1]):
                return bytes([LS_LOST])
            return bytes([LS_OK]) + bytes(self.mem[addr:addr + n])
        data = bytes(p[7:])
        if len(data) != n:
            return bytes([LS_BAD])
        self.mem[addr:addr + n] = data                 # whole request validated first, then committed in one step
        for pg in range(first, last + 1):
            self.present[pg] = 1
        self.writes_applied += 1
        return bytes([LS_OK]) + struct.pack("<H", crc16(bytes(self.mem[addr:addr + n])))

    def feed(self, data):
        """Bytes from the Arduino in, reply bytes out."""
        return self._answer(self.parser.feed(data))

    def idle(self):
        return self._answer(self.parser.idle())

    def _answer(self, frames):
        out = b""
        for ftype, seq, p in frames:
            out += self.handle(ftype, seq, p)
        return out


def serve(port, baud=250000, capacity=65536):      # pragma: no cover - needs the device-side transport
    import serial
    br = Bridge(capacity)
    with serial.Serial(port, baud, timeout=0.01) as s:
        while True:
            d = s.read(256)
            r = br.feed(d) if d else br.idle()
            if r:
                s.write(r)


if __name__ == "__main__":                          # pragma: no cover
    import sys
    serve(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 250000)
