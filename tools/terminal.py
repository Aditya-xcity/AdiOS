"""AdiOS serial terminal (Windows). A dumb keyboard pipe: every keystroke is sent
immediately and the Arduino does ALL line editing, echo, LCD rendering, viewer
navigation and command execution. This tool only translates keys, reconnects and colours.
(Command history will live in AdiOS itself, not here.)

    python tools\\terminal.py [--port PORT] [--color green|amber|none] [--no-reset]

Key               byte  Entry mode (command line)      Viewer mode (LCD output)
----------------  ----  -----------------------------  ------------------------
printable         ch    insert at cursor               leaves viewer, key kept
Enter             0x0D  execute                        close viewer
Backspace         0x08  delete before cursor           -
Left / Right      0x02 / 0x06   move cursor            -
Home / End        0x01 / 0x05   start / end of line    top / bottom
Up                0x10  open viewer on last output     up 1 line
Down              0x0E  -                              down 1 line
PageUp / PageDown 0x19 / 0x16   (PageUp opens viewer)  up / down 2 lines
Esc               0x1B  erase the line                 close viewer
Ctrl+C            0x03  cancel line, new prompt        close viewer
Ctrl+U            0x15  erase the line                 -
Ctrl+L            0x0C  clear terminal display         clear terminal display
Ctrl+]            exit this terminal (nothing is sent)

External memory: when the Arduino asks (shell command `link up`) this terminal switches to 250000 baud, sends keys
as KEY frames and serves the Arduino's memory requests from laptop RAM. It never decides anything; it falls back
to 9600 after 4 s without a frame.
"""
import argparse
import os
import sys
import time

import serial

from _common import DEFAULT_BAUD, DEFAULT_PORT, require_port
from hostlink import HostLink
from storage_bridge import Bridge

try:
    import msvcrt
except ImportError:
    sys.exit("terminal.py currently supports Windows only (uses msvcrt).")

COLORS = {"green": "\x1b[32m", "amber": "\x1b[38;5;214m", "none": ""}

# Windows extended-key scan codes (second byte after 0x00/0xE0) -> device event byte
EXT_KEYS = {
    "H": b"\x10",   # Up
    "P": b"\x0e",   # Down
    "K": b"\x02",   # Left
    "M": b"\x06",   # Right
    "G": b"\x01",   # Home
    "O": b"\x05",   # End
    "I": b"\x19",   # PageUp
    "Q": b"\x16",   # PageDown
}
PASS_THROUGH = {"\r": b"\r", "\x08": b"\x08", "\x1b": b"\x1b", "\x03": b"\x03",
                "\x15": b"\x15", "\x0c": b"\x0c"}


def open_port(port, baud, reset):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, baud, 0
    if not reset:
        s.dtr = False   # best effort: avoid the auto-reset pulse on open
    s.open()
    return s


def handle_key(ser, ch):
    """Translate one console key to device bytes. Returns False to exit."""
    if ch == "\x1d":                                   # Ctrl+]
        return False
    if ch in ("\x00", "\xe0"):                         # extended key prefix
        k = msvcrt.getwch()
        if k in EXT_KEYS:
            ser.write(EXT_KEYS[k])
        return True                                    # Delete, F-keys, ... are ignored
    if ch in PASS_THROUGH:
        ser.write(PASS_THROUGH[ch])
    elif ch.isprintable():
        ser.write(ch.encode("ascii", "replace"))
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--baud", type=int, default=DEFAULT_BAUD)
    ap.add_argument("--color", choices=COLORS, default="green")
    ap.add_argument("--capacity", type=int, default=1024, help="external memory offered to the Arduino, in KB (default 1024)")
    ap.add_argument("--image", action="append", default=[], metavar="FILE[@ADDR]",
                    help="preload a program image (from tools/asm.py) into the bridge memory at ADDR (default 0x0100); repeatable")
    ap.add_argument("--ram64k", action="store_true", help="define the first 64 KB of bridge memory as zeroed RAM (what the virtual CPU needs for its stack and data)")
    ap.add_argument("--no-reset", action="store_true", help="try not to reset the board on connect")
    a = ap.parse_args()
    a.port = require_port(a.port)

    os.system("")  # enable ANSI escapes in the Windows console
    out = sys.stdout
    out.write(COLORS[a.color])
    print(f"[AdiOS terminal on {a.port} @ {a.baud}. Ctrl+] to exit]")

    ser = None
    link = None
    keys = None
    bridge = Bridge(capacity=a.capacity * 1024)      # laptop RAM that the Arduino may use as external memory
    if a.ram64k:
        bridge.load_image(0, bytes(65536))
    for spec in a.image:
        name, _, at = spec.partition("@")
        data = open(name, "rb").read()
        bridge.load_image(int(at, 0) if at else 0x0100, data)
        print(f"[image {name}: {len(data)} bytes at 0x{int(at, 0) if at else 0x0100:04X}]")
    warned = False
    try:
        while True:
            if ser is None:
                try:
                    ser = open_port(a.port, a.baud, not a.no_reset)
                    link = HostLink(ser, bridge, log=lambda m: print(f"\n[{m}]"))
                    keys = type("Keys", (), {"write": staticmethod(link.send_keys)})
                    print(f"\n[connected to {a.port}]")
                    warned = False
                except (serial.SerialException, OSError):
                    if not warned:
                        print(f"[waiting for {a.port} ...]")
                        warned = True
                    time.sleep(1)
                    continue
            try:
                data = link.poll()
                if data:
                    out.write(data.decode("ascii", "replace"))
                    out.flush()
                while msvcrt.kbhit():
                    if not handle_key(keys, msvcrt.getwch()):
                        return
            except (serial.SerialException, OSError):
                print("\n[disconnected - reconnecting]")
                try:
                    ser.close()
                except Exception:
                    pass
                ser = None
                continue
            time.sleep(0.005)
    except KeyboardInterrupt:
        pass
    finally:
        out.write("\x1b[0m\n")
        if ser:
            ser.close()


if __name__ == "__main__":
    main()
