"""Packs a text .song file into AdiOS note bytes (docs/MUSIC_SOURCES.md, music_core.h).

    python tools/song_pack.py songs/example.song [--c] [--xwrite]

File format (one song per file):
    # comment
    name: Twinkle            (at most 8 characters)
    tempo: 100               (quarter notes per minute, 40..250)
    C4/4 C4/4 G4/4 G4/4 A4/4 A4/4 G4/8 R/4
Each note is NAME/UNITS: NAME = R (rest) or C4..C6 with # for sharps (C#4, F#5); UNITS = length in sixteenths
(1, 2, 3, 4, 6, 8, 12 or 16). The output byte is (pitch << 3) | code, exactly what the firmware plays.

Status: the packer and its format are tested on the host. The firmware does NOT load external songs yet,
because the music engine and the external-memory profile do not fit in one image (docs/ARCHITECTURE.md).
"""
import re
import sys

UNITS = {1: 0, 2: 1, 3: 2, 4: 3, 6: 4, 8: 5, 12: 6, 16: 7}
NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def pitch_of(name):
    if name.upper() == "R":
        return 0
    m = re.fullmatch(r"([A-Ga-g])(#?)(\d)", name)
    if not m:
        raise ValueError(f"bad note name {name!r}")
    base = NAMES.index(m.group(1).upper() + m.group(2))
    octave = int(m.group(3))
    p = (octave - 4) * 12 + base + 1                      # C4 = 1
    if not 1 <= p <= 30:
        raise ValueError(f"{name}: outside C4..F6")
    return p


def pack_note(token):
    name, _, u = token.partition("/")
    if not u or not u.isdigit() or int(u) not in UNITS:
        raise ValueError(f"bad duration in {token!r} (use 1,2,3,4,6,8,12,16)")
    return (pitch_of(name) << 3) | UNITS[int(u)]


def parse(text):
    name, tempo, notes = None, None, []
    for raw in text.splitlines():
        line = raw.split("#", 1)[0] if raw.lstrip().startswith("#") else raw
        line = line.strip()
        if not line:
            continue
        if line.lower().startswith("name:"):
            name = line[5:].strip()
        elif line.lower().startswith("tempo:"):
            tempo = int(line[6:])
        else:
            notes += [pack_note(t) for t in line.split()]
    if not name or len(name) > 8:
        raise ValueError("name: required, at most 8 characters")
    if tempo is None or not 40 <= tempo <= 250:
        raise ValueError("tempo: required, 40..250")
    if not 1 <= len(notes) <= 255:
        raise ValueError("1..255 notes")
    return name, tempo, bytes(notes)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        sys.exit(__doc__)
    name, tempo, notes = parse(open(args[0]).read())
    if "--c" in sys.argv:
        print(f"static const uint8_t {name.lower()}[] PROGMEM = {{ " + ", ".join(f"0x{b:02X}" for b in notes) + " };")
    elif "--xwrite" in sys.argv:
        for i in range(0, len(notes), 5):
            print("xwrite H %d %s" % (i, " ".join(str(b) for b in notes[i:i + 5])))
    else:
        print(f"{name} tempo={tempo} notes={len(notes)}: " + notes.hex())
