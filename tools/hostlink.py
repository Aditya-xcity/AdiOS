"""Host side of the AdiOS link, as a library: serial port + frame demultiplexer + storage bridge.

The laptop only (a) shows text, (b) forwards keys, (c) stores bytes for the Arduino. This class is shared by
terminal.py and the device tests, so both speak exactly the same protocol.

Rules implemented here (docs/PROTOCOL.md):
  * 9600 raw text until the Arduino sends a BAUD request; the ACK goes out at the OLD rate, then the port
    switches. If no valid frame arrives within `hello_wait` seconds the port reverts to 9600.
  * Linked: keystrokes travel only inside KEY frames; the link must show a frame at least every
    `silence` seconds (the Arduino pings once a second) or the port reverts to 9600 (Arduino reset/crash).
"""
import time

from storage_bridge import Bridge, Demux, LT_BAUD, LT_KEY, encode

BASE_BAUD = 9600
KEY_CHUNK = 8
IDLE_S = 0.020                        # a partial frame is abandoned only after this much line silence (docs/PROTOCOL.md; firmware link_rx_timeout)


class HostLink:
    def __init__(self, ser, bridge=None, silence=4.0, hello_wait=3.0, log=None):
        self.ser = ser
        self.bridge = bridge if bridge is not None else Bridge()
        self.demux = Demux()
        self.linked = False
        self.silence = silence
        self.hello_wait = hello_wait
        self.last_frame = 0.0
        self.switched_at = 0.0
        self.log = log or (lambda m: None)
        self.frames_seen = 0
        self.reverts = 0
        self.garbage = 0
        self.mute = False                 # tests: read frames but never answer (a dead or stalled bridge)
        self.keybuf = bytearray()
        self.key_at = 0.0
        self.fault_hook = None            # tests: f(frame_bytes) -> bytes to actually send (or None to drop)
        self.clock = time.monotonic       # tests: replaced by a fake clock
        self.rx_at = self.clock()         # when a byte last arrived

    # ---- device -> screen -------------------------------------------------------------------------
    def poll(self):
        """Reads what is waiting, answers frames, returns the console text bytes."""
        n = self.ser.in_waiting
        data = self.ser.read(n) if n else b""
        now = self.clock()
        if data:
            self.rx_at = now
            text, frames = self.demux.feed(data)
        elif now - self.rx_at >= IDLE_S:
            # Only a real stall abandons a partial frame. A USB-serial adapter delivers a 40-byte frame in several reads a millisecond
            # or more apart; abandoning on the first empty read destroyed such frames and spilled their payload out as console text.
            self.rx_at = now
            text, frames = self.demux.idle()
        else:
            text, frames = b"", []
        for ftype, seq, payload in frames:
            self.frames_seen += 1
            if self.mute:
                continue
            self.last_frame = now
            reply = self.bridge.handle(ftype, seq, payload)
            self._send(reply)
            if ftype == LT_BAUD and self.bridge.pending_baud:
                self._switch(self.bridge.pending_baud)
                self.bridge.pending_baud = None
        if frames:
            self.garbage = 0
        self.garbage += text.count(bytes([0])) + text.count(bytes([255]))
        if self.linked and self.garbage >= 8:
            # the board is talking at 9600 (reset, crash, `link down`): at this rate its text is framing garbage
            self.revert("framing garbage: board is back at 9600")
            return b""
        if self.linked and self.keybuf and now >= self.key_at:       # pace keys: one small frame per 8 ms
            chunk = bytes(self.keybuf[:KEY_CHUNK]); del self.keybuf[:KEY_CHUNK]
            self._send(encode(LT_KEY, 0, chunk))
            self.key_at = now + 0.008
        if self.linked:
            ref = max(self.last_frame, self.switched_at)
            limit = self.silence if self.frames_seen_since_switch else self.hello_wait
            if now - ref > limit:
                self.revert("no frames for %.1f s" % (now - ref))
        return text

    def _send(self, data):
        if not data:
            return
        if self.fault_hook:
            data = self.fault_hook(data)
            if not data:
                return
        self.ser.write(data)

    def _switch(self, baud):
        self.ser.flush()                              # the ACK must leave at the old rate
        time.sleep(0.01)
        self.ser.baudrate = baud
        self.demux = Demux()
        self.garbage = 0
        self.linked = baud != BASE_BAUD                 # a BAUD request for 9600 is the Arduino ending the link politely
        self.switched_at = self.clock()
        self.log("link: %d baud" % baud)

    def revert(self, why=""):
        if not self.linked:
            return
        self.ser.baudrate = BASE_BAUD
        self.linked = False
        self.demux = Demux()
        self.reverts += 1
        self.log("link: back to 9600 (%s)" % why)

    @property
    def frames_seen_since_switch(self):
        return self.last_frame > self.switched_at

    # ---- keyboard -> device -----------------------------------------------------------------------
    def send_keys(self, keys: bytes):
        if not keys:
            return
        if not self.linked:
            self.ser.write(keys)
            return
        self.keybuf += keys                           # sent by poll(), paced, so the Arduino's 15-byte key queue cannot overflow
