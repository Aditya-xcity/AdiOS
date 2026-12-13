"""Compile a sketch with arduino-cli and print flash/SRAM usage.

    python tools\\build.py [--sketch adios|diagnostics] [--fqbn arduino:avr:uno]
"""
import argparse
import re
import subprocess
import sys

from _common import BUILD_DIR, ROOT, SKETCHES, add_common_args, arduino_cli


def build_dir_for(sketch: str, debug: bool, no_music: bool = False, vm: bool = False, lang: bool = False, cpu: bool = False, arcade: bool = False, gfx: bool = False, appstats: bool = False):
    return BUILD_DIR / (sketch + ("-debug" if debug else "") + ("-nomusic" if no_music else "") + ("-vm" if vm else "") + ("-lang" if lang else "") + ("-cpu" if cpu else "") + ("-arcade" if arcade else "") + ("-gfx" if gfx else "") + ("-stats" if appstats else ""))


# -mcall-prologues: shared function prologues/epilogues, -414 B measured (LTO needs it at link time too)
import os
SIZE_FLAGS = "-mcall-prologues -fno-inline-small-functions -mrelax" + (" " + os.environ["ADIOS_EXTRA_FLAGS"] if os.environ.get("ADIOS_EXTRA_FLAGS") else "")  # experiments only (phase 8)


def build(sketch: str, fqbn: str, debug: bool = False, no_music: bool = False, vm: bool = False, lang: bool = False, cpu: bool = False, arcade: bool = False, gfx: bool = False, appstats: bool = False) -> int:
    out_dir = build_dir_for(sketch, debug, no_music, vm, lang, cpu, arcade, gfx, appstats)
    cmd = [arduino_cli(), "compile", "--fqbn", fqbn, "--warnings", "more",
           "--build-path", str(out_dir)]
    cpp_flags = SIZE_FLAGS + (" -DADIOS_DEBUG=1" if debug else "") + (" -DADIOS_MUSIC=0" if no_music else "") + (" -DADIOS_VM=1 -DADIOS_BUZZER=0 -DADIOS_POOLCMDS=0" if vm else "") + (" -DADIOS_LANG=1 -DADIOS_BUZZER=0" if lang else "") + (" -DADIOS_VM=1 -DADIOS_CPU=1 -DADIOS_XCMDS=0 -DADIOS_BUZZER=0 -DADIOS_POOLCMDS=0 -DADIOS_MUSIC=0" if cpu else "")
    if appstats:
        cpp_flags += " -DADIOS_APPSTATS=1 -DADIOS_CPUTRAIN=0"   # measurement build: see config.h
    if gfx:
        cpp_flags += " -DADIOS_GFX=1 -DADIOS_VMSTAT=0 -DLINK_CACHE_FRAMES=6"            # LCD graphics API for CPU applications (use with --cpu)
    if arcade:
        cpp_flags += " -DADIOS_ARCADE=1 -DADIOS_POOLCMDS=0"
    if sketch == "linktest":                      # the spike reuses the production LCD driver
        cpp_flags += " -I" + str(ROOT / "firmware" / "adios" / "src").replace("\\", "/")
    cmd += ["--build-property", f"compiler.c.extra_flags={SIZE_FLAGS}",
            "--build-property", f"compiler.cpp.extra_flags={cpp_flags}",
            "--build-property", f"compiler.c.elf.extra_flags={SIZE_FLAGS}"]
    cmd.append(str(SKETCHES[sketch]))
    r = subprocess.run(cmd, capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    if r.returncode:
        sys.stderr.write(r.stderr)
        return r.returncode
    m = re.search(r"uses (\d+) bytes \((\d+)%\).*?Maximum is (\d+)", r.stdout, re.S)
    v = re.search(r"Global variables use (\d+) bytes \((\d+)%\)", r.stdout)
    if m and v:
        print(f"\n[{sketch}{' DEBUG' if debug else ''}{' NO-MUSIC' if no_music else ''}{' VM' if vm else ''}{' LANG' if lang else ''}{' CPU' if cpu else ''}] flash {m.group(1)}/{m.group(3)} B ({m.group(2)}%)  "
              f"static SRAM {v.group(1)}/2048 B ({v.group(2)}%)")
    return 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    add_common_args(ap)
    a = ap.parse_args()
    sys.exit(build(a.sketch, a.fqbn, a.debug, a.no_music, a.vm, a.lang, a.cpu, a.arcade, a.gfx, a.appstats))
