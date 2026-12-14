"""Shared helpers for AdiOS host tools. Host tools never run AdiOS logic."""
import argparse
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def detect_port():
    """The serial port of the board: $ADIOS_PORT, else the only USB serial port found (Arduino, CH340, FTDI, CP210x), else None."""
    import os
    if os.environ.get("ADIOS_PORT"):
        return os.environ["ADIOS_PORT"]
    try:
        from serial.tools import list_ports
        ports = [p for p in list_ports.comports()
                 if p.vid in (0x2341, 0x2A03, 0x1A86, 0x0403, 0x10C4) or "arduino" in (p.description or "").lower()
                 or "USB Serial" in (p.description or "") or "ttyUSB" in p.device or "ttyACM" in p.device]
    except Exception:
        return None
    return ports[0].device if len(ports) == 1 else None


DEFAULT_PORT = detect_port()


def require_port(port):
    """Exit with a helpful message when no port was given and none could be detected."""
    if port:
        return port
    try:
        from serial.tools import list_ports
        found = ", ".join(p.device for p in list_ports.comports()) or "none"
    except Exception:
        found = "unknown"
    sys.exit(f"error: no serial port selected. Pass --port (available: {found}) or set ADIOS_PORT.")
DEFAULT_FQBN = "arduino:avr:uno"
DEFAULT_BAUD = 9600
SKETCHES = {
    "adios": ROOT / "firmware" / "adios",
    "diagnostics": ROOT / "firmware" / "diagnostics",
    "linktest": ROOT / "firmware" / "linktest",   # link qualification spike, not part of AdiOS
}
BUILD_DIR = ROOT / "build"


def arduino_cli() -> str:
    exe = shutil.which("arduino-cli")
    if not exe:
        sys.exit("error: arduino-cli not found on PATH (this tool does not install it)")
    return exe


def add_common_args(p: argparse.ArgumentParser, sketch: bool = True) -> None:
    p.add_argument("--port", default=DEFAULT_PORT, help="serial port (default: $ADIOS_PORT, else the only USB serial port found)")
    p.add_argument("--fqbn", default=DEFAULT_FQBN, help=f"board (default {DEFAULT_FQBN})")
    p.add_argument("--baud", type=int, default=DEFAULT_BAUD)
    if sketch:
        p.add_argument("--sketch", choices=sorted(SKETCHES), default="adios")
        p.add_argument("--no-music", action="store_true", help="build without the music engine (ADIOS_MUSIC=0)")
        p.add_argument("--vm", action="store_true", help="external-memory profile (ADIOS_VM=1: link, page cache, x* commands)")
        p.add_argument("--lang", action="store_true", help="AdiScript profile (ADIOS_LANG=1: numbered-line programs in EEPROM, `prog`, `run prog`)")
        p.add_argument("--cpu", action="store_true", help="virtual-CPU profile (external memory + AdiCPU-8: `cpu`, `run cpu`)")
        p.add_argument("--arcade", action="store_true", help="arcade profile (ADIOS_ARCADE=1: LCD graphics, `game dino`); keeps music")
        p.add_argument("--gfx", action="store_true", help="LCD graphics ports for CPU applications (ADIOS_GFX=1; use with --cpu): games without reflashing")
        p.add_argument("--appstats", action="store_true", help="measurement build for CPU applications (with --cpu --gfx): prints FPS/cache/latency counters at Esc; drops the cpu trainer command")
        p.add_argument("--debug", action="store_true",
                       help="diagnostic build (ADIOS_DEBUG=1: LCD dump + test commands); needed by tools\\test.py LCD checks")
