"""Compile, then upload to the board. Close terminal.py first (it holds the port).

    python tools\\upload.py [--port PORT] [--sketch adios|diagnostics]
"""
import argparse
import subprocess
import sys

import serial.tools.list_ports

from _common import add_common_args, arduino_cli, require_port
from build import build, build_dir_for

if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    add_common_args(ap)
    a = ap.parse_args()
    a.port = require_port(a.port)

    ports = [p.device for p in serial.tools.list_ports.comports()]
    if a.port not in ports:
        sys.exit(f"error: {a.port} not present. Available: {', '.join(ports) or 'none'}")

    try:                                   # fail early if another program holds the port
        serial.Serial(a.port, a.baud).close()
    except serial.SerialException as e:
        sys.exit(f"error: {a.port} is busy ({e}). Close terminal.py / Serial Monitor first.")

    rc = build(a.sketch, a.fqbn, a.debug, a.no_music, a.vm, a.lang, a.cpu, a.arcade, a.gfx, a.appstats)
    if rc:
        sys.exit(rc)

    print(f"\nUploading '{a.sketch}'{' (DEBUG build)' if a.debug else ''} to {a.port} ...")
    cmd = [arduino_cli(), "upload", "-p", a.port, "--fqbn", a.fqbn,
           "--input-dir", str(build_dir_for(a.sketch, a.debug, a.no_music, a.vm, a.lang, a.cpu, a.arcade, a.gfx, a.appstats))]
    r = subprocess.run(cmd)
    if r.returncode:
        print("Upload failed. Is another program (terminal.py, Serial Monitor) holding the port?")
    sys.exit(r.returncode)
