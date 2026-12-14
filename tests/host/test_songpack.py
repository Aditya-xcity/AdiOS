"""song_pack: byte format must equal the firmware's N(p,u) macro; the shipped Twinkle bytes are the oracle."""
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import song_pack as sp


class T(unittest.TestCase):
    def test_matches_firmware_twinkle(self):
        # evaluate the firmware's own array from songs.cpp
        src = (ROOT / "firmware/adios/src/kernel/songs.cpp").read_text()
        body = re.search(r"twinkle\[\] PROGMEM = \{(.*?)\};", src, re.S).group(1)
        names = {"R": 0}
        for i, n in enumerate("C4 CS4 D4 DS4 E4 F4 FS4 G4 GS4 A4 AS4 B4 C5".split()):
            names[n] = i + 1
        units = {"U4": 3, "U8": 5}
        units0 = {"U4": 3, "U8": 5}
        fw = [(names[m.group(1)] << 3) | units0[m.group(2)] for m in re.finditer(r"N\((\w+),(\w+)\)", body)]
        toks = []
        for m in re.finditer(r"N\((\w+),(\w+)\)", body):
            n = m.group(1)
            n = n if n == "R" else (n[0] + ("#" if n[1] == "S" else "") + n[-1])
            toks.append("%s/%d" % (n, 4 if units[m.group(2)] == 3 else 8))
        text = "name: Twinkle" + chr(10) + "tempo: 100" + chr(10) + " ".join(toks)
        _, _, notes = sp.parse(text)
        self.assertEqual(list(notes), fw)

    def test_pitches_and_errors(self):
        self.assertEqual(sp.pitch_of("C4"), 1)
        self.assertEqual(sp.pitch_of("A4"), 10)
        self.assertEqual(sp.pitch_of("C5"), 13)
        self.assertEqual(sp.pitch_of("F6"), 30)
        self.assertEqual(sp.pitch_of("R"), 0)
        for bad in ("B3", "F#6", "H4", "C"):
            with self.assertRaises(ValueError):
                sp.pitch_of(bad)
        with self.assertRaises(ValueError):
            sp.pack_note("C4/5")
        with self.assertRaises(ValueError):
            sp.parse("name: TooLongName\ntempo: 100\nC4/4")
        with self.assertRaises(ValueError):
            sp.parse("name: x\ntempo: 300\nC4/4")


if __name__ == "__main__":
    unittest.main()
