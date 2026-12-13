"""Shared helpers for AdiOS host tools. Host tools never run AdiOS logic."""
import argparse
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_PORT = "COM11"
DEFAULT_FQBN = "arduino:avr:uno"
DEFAULT_BAUD = 9600
SKETCHES = {
    "adios": ROOT / "firmware" / "adios",
    "diagnostics": ROOT / "firmware" / "diagnostics",
    "linktest": ROOT / "firmware" / "linktest",   # phase 1.2 spike, not part of AdiOS
}
BUILD_DIR = ROOT / "build"


def arduino_cli() -> str:
    exe = shutil.which("arduino-cli")
    if not exe:
        sys.exit("error: arduino-cli not found on PATH (this tool does not install it)")
    return exe


def add_common_args(p: argparse.ArgumentParser, sketch: bool = True) -> None:
    p.add_argument("--port", default=DEFAULT_PORT, help=f"serial port (default {DEFAULT_PORT})")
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
