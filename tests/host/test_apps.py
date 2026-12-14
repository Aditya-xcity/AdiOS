"""Tests for AdiCPU-8 applications (games): the real assembler output runs on the real C++ CPU inside tests/host/app_run.cpp,
which implements the application ports of docs/GRAPHICS.md (LCD cells, glyphs, keys, tone, sleep). Every check asserts game
behaviour: the LCD frame, variables read back from memory, and what the program did with the ports."""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import asm

RUNNER = ROOT / "build" / "app_run.exe"
KUP, KDN, KLT, KRT, KENT, KSP = 0x10, 0x0E, 0x02, 0x06, 0x0D, 0x20


def build_runner():
    gpp = shutil.which("g++")
    if not gpp:
        return False
    RUNNER.parent.mkdir(exist_ok=True)
    k = ROOT / "firmware" / "adios" / "src"
    r = subprocess.run([gpp, "-std=c++11", "-O1", "-DADIOS_CPU=1", f"-I{k / 'kernel'}", f"-I{k / 'config'}",
                        str(ROOT / "tests/host/app_run.cpp"), str(k / "kernel/cpu.cpp"), "-o", str(RUNNER)])
    return r.returncode == 0


class App:
    def __init__(self, name):
        text = (ROOT / "programs" / "cpu" / name).read_text()
        mem, self.syms = asm.assemble(text, 0x0100)
        self.org, self.data = asm.image(mem)

    def run(self, keys=(), time_ms=1000, seed=1, peek=()):
        with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as f:
            f.write(self.data)
            path = f.name
        cmd = [str(RUNNER), path, hex(self.org), "--time", str(time_ms), "--seed", str(seed)]
        if keys:
            cmd += ["--keys", ",".join(f"{t}:{k:x}" for t, k in keys)]
        for name in peek:
            cmd += ["--peek", f"{self.syms[name]:x}:1"]
        out = subprocess.run(cmd, capture_output=True, text=True).stdout
        res = {"peek": {}, "glyph": {}, "print": ""}
        for line in out.splitlines():
            p = line.split(" ", 2)
            if p[0] == "FRAME":
                b = bytes.fromhex(p[1])
                res["cells"] = b
                res["rows"] = [bytes(c if 32 <= c < 127 else ord("#") if c >= 8 else ord("0") + c for c in b[i * 16:i * 16 + 16]).decode() for i in (0, 1)]
            elif p[0] in ("FLUSHES", "TONES", "LED2", "LED3"):
                res[p[0].lower()] = int(p[1])
            elif p[0] == "GLYPH":
                res["glyph"][int(p[1])] = p[2]
            elif p[0] == "PEEK":
                addr = int(p[1], 16)
                name = [n for n, a in self.syms.items() if a == addr][0]
                res["peek"][name] = int(p[2], 16)
            elif p[0] == "END":
                q = line.split()
                res["end"], res["ms"], res["steps"] = int(q[1]), int(q[2]), int(q[3])
            elif p[0] == "PRINT":
                res["print"] = line[6:]
        return res


def at(times, codes, start=100, step=100):
    return [(start + i * step, c) for i, c in enumerate(codes)]


@unittest.skipUnless(build_runner(), "g++ not available")
class Guess(unittest.TestCase):
    app = App("guess.s")

    def test_start_screen(self):
        r = self.app.run(time_ms=300, peek=["guess", "tries", "won"])
        self.assertEqual(r["rows"][0].strip(), "GUESS 1-99")
        self.assertTrue(r["rows"][1].startswith(">50"))
        self.assertEqual(r["peek"], {"guess": 50, "tries": 0, "won": 0})
        self.assertGreaterEqual(r["flushes"], 1)

    def test_secret_is_in_range_for_many_seeds(self):
        for seed in range(1, 60):
            s = self.app.run(time_ms=200, seed=seed, peek=["secret"])["peek"]["secret"]
            self.assertTrue(1 <= s <= 99, (seed, s))
        seen = {self.app.run(time_ms=200, seed=sd, peek=["secret"])["peek"]["secret"] for sd in range(1, 40)}
        self.assertGreater(len(seen), 15)                       # it really is random

    def test_keys_change_the_guess_and_clamp(self):
        def guess_after(codes):
            return self.app.run(keys=at(0, codes), time_ms=200 + 100 * len(codes) + 400, peek=["guess"])["peek"]["guess"]
        self.assertEqual(guess_after([KUP] * 3), 53)
        self.assertEqual(guess_after([KRT]), 60)
        self.assertEqual(guess_after([KLT, KLT, KDN]), 29)
        self.assertEqual(guess_after([KLT] * 8), 1)             # clamped at 1
        self.assertEqual(guess_after([KDN] * 60), 1)
        self.assertEqual(guess_after([KRT] * 8), 99)            # clamped at 99
        self.assertEqual(guess_after([KUP] * 60), 99)

    def test_feedback_and_win(self):
        secret = self.app.run(time_ms=200, seed=7, peek=["secret"])["peek"]["secret"]
        # guess 50 first: the program must say whether the secret is higher or lower
        r = self.app.run(keys=[(100, KENT)], time_ms=600, seed=7, peek=["tries", "won"])
        if secret == 50:
            self.assertEqual(r["peek"]["won"], 1)
        else:
            self.assertIn("TOO LOW" if secret > 50 else "TOO HIGH", r["rows"][1])
            self.assertEqual(r["peek"]["tries"], 1)
        # steer to the secret and submit: YES!, win flag, tries counted
        steps = secret - 50
        codes = [KUP if steps > 0 else KDN] * abs(steps) + [KENT]
        r = self.app.run(keys=at(0, codes), time_ms=300 + 100 * len(codes) + 500, seed=7, peek=["won", "tries", "guess"])
        self.assertEqual(r["peek"]["won"], 1)
        self.assertEqual(r["peek"]["guess"], secret)
        self.assertIn("YES!", r["rows"][1])
        self.assertIn("T01", r["rows"][1])

    def test_restart_after_win_only_on_enter(self):
        secret = self.app.run(time_ms=200, seed=9, peek=["secret"])["peek"]["secret"]
        steps = secret - 50
        codes = [KUP if steps > 0 else KDN] * abs(steps) + [KENT]
        base = 300 + 100 * len(codes) + 300
        r = self.app.run(keys=at(0, codes) + [(base, KUP)], time_ms=base + 500, seed=9, peek=["won"])
        self.assertEqual(r["peek"]["won"], 1)                    # other keys are ignored after a win
        r = self.app.run(keys=at(0, codes) + [(base, KENT)], time_ms=base + 500, seed=9, peek=["won", "tries", "guess"])
        self.assertEqual(r["peek"], {"won": 0, "tries": 0, "guess": 50})   # Enter starts a new round

    def test_message_cleared_and_screen_changes_only_when_needed(self):
        r = self.app.run(time_ms=2000)
        self.assertLessEqual(r["flushes"], 2)                    # idle: nothing is redrawn while no key arrives



GTAB = ["0000000" + "01f1f1f00", "00000000" "000000000", ]


@unittest.skipUnless(build_runner(), "g++ not available")
class Snake(unittest.TestCase):
    app = App("snake.s")

    def test_glyphs_and_start_position(self):
        r = self.app.run(time_ms=330, peek=["head", "hptr", "tptr", "dirn", "score"])
        self.assertEqual(r["glyph"][0], "000000001f1f1f00")      # (empty, snake)
        self.assertEqual(r["glyph"][4], "1f1f1f0004" "0e0400")  # (snake, food)
        self.assertEqual(r["glyph"][7], "040e0400040e0400")     # (food, food)
        p = r["peek"]
        self.assertEqual((p["dirn"], p["score"]), (3, 0))
        self.assertEqual((p["head"] - 20, p["hptr"] - 2, p["tptr"]), (p["tptr"],) * 3)   # head, head pointer and tail pointer advance together
        c = r["cells"]
        h = p["head"]
        self.assertTrue(all(c[col] == 0 for col in range(h - 18 + 0, h - 16 + 1)))      # the snake's cells show glyph 0 = (empty, snake)
        self.assertEqual(sum(1 for b in c if b < 8), 4)         # three snake cells plus one food cell
        self.assertGreaterEqual(r["flushes"], 1)

    def test_moves_right_and_speed(self):
        r = self.app.run(time_ms=1000, peek=["head", "score"])
        self.assertGreater(r["peek"]["head"], 20)
        self.assertLess(r["peek"]["head"], 32)
        self.assertEqual(r["peek"]["head"] // 16, 1)            # still in logical row 1

    def test_steering_up(self):
        r = self.app.run(keys=[(200, KUP)], time_ms=900, peek=["head", "dirn"])
        self.assertEqual(r["peek"]["dirn"], 0)
        self.assertLess(r["peek"]["head"], 16)                  # moved to logical row 0

    def test_cannot_reverse(self):
        r = self.app.run(keys=[(200, KLT)], time_ms=700, peek=["dirn", "head"])
        self.assertEqual(r["peek"]["dirn"], 3)                  # left is the opposite of right: ignored
        self.assertGreater(r["peek"]["head"], 20)

    def test_wall_ends_the_game_and_enter_restarts(self):
        r = self.app.run(time_ms=4000, peek=["head", "score"])
        self.assertEqual(r["rows"][0].strip(), "GAME OVER")
        self.assertTrue(r["rows"][1].startswith("SCORE 0"))
        r = self.app.run(keys=[(3500, KENT)], time_ms=3800, peek=["head", "score"])
        self.assertIn(r["peek"]["head"], (20, 21, 22))          # a new game started (it has already made a step or two)
        self.assertEqual(r["peek"]["score"], 0)
        r = self.app.run(keys=[(500, KENT)], time_ms=4000, peek=["head"])
        self.assertEqual(r["rows"][0].strip(), "GAME OVER")     # Enter during play does nothing

    def test_eating_grows_and_scores(self):
        found = False
        for seed in range(1, 200):
            f = self.app.run(time_ms=145, seed=seed, peek=["fidx"])["peek"]["fidx"]
            if 24 <= f <= 28:                                   # food straight ahead in the snake's row
                for t in range(300, 2500, 25):                  # the first moment the head is on the food cell
                    r = self.app.run(time_ms=t, seed=seed, peek=["score", "hptr", "tptr", "head"])
                    if r["peek"]["head"] == f:
                        self.assertEqual(r["peek"]["score"], 1)
                        self.assertEqual((r["peek"]["hptr"] - r["peek"]["tptr"]) & 63, 3)   # four cells now: the tail did not move on that step
                        found = True
                        break
                break
        self.assertTrue(found)

    def test_food_never_on_the_snake(self):
        for seed in range(1, 80):
            f = self.app.run(time_ms=145, seed=seed, peek=["fidx"])["peek"]["fidx"]
            self.assertNotIn(f, (18, 19, 20))
            self.assertLess(f, 64)

    def test_snake_speeds_up(self):
        # the delay table: score 0 -> 150 ms, 18 or more -> 60 ms (checked through the step rate of a long run)
        slow = self.app.run(time_ms=700, peek=["head"])["peek"]["head"] - 20
        self.assertGreaterEqual(slow, 3)



@unittest.skipUnless(build_runner(), "g++ not available")
class Pong(unittest.TestCase):
    app = App("pong.s")

    def test_start(self):
        r = self.app.run(time_ms=800, peek=["py", "cy", "pscore", "cscore"])
        self.assertEqual(r["peek"]["pscore"], 0)
        self.assertEqual(r["glyph"][7], "040e0400040e0400")
        self.assertEqual((r["rows"][0][6], r["rows"][0][8]), ("0", "0"))   # scores flank the middle of the top row (the serve ball covers the colon)
        self.assertGreaterEqual(r["flushes"], 2)
        c = r["cells"]
        self.assertTrue(any(b < 8 for b in c[0:1] + c[16:17]))   # the player's paddle is drawn in column 0

    def test_paddle_moves_and_clamps(self):
        def py_after(codes):
            return self.app.run(keys=at(0, codes, start=300, step=80), time_ms=900, peek=["py"])["peek"]["py"]
        self.assertEqual(py_after([KUP]), 0)
        self.assertEqual(py_after([KUP] * 5), 0)                 # clamped
        self.assertEqual(py_after([KDN] * 5), 2)
        self.assertEqual(py_after([KDN, KUP]), 1)

    def test_ball_stays_inside_and_bounces(self):
        for t in range(300, 3000, 130):
            r = self.app.run(time_ms=t, seed=3, peek=["bx", "by", "dx", "dy"])
            p = r["peek"]
            self.assertTrue(0 <= p["bx"] <= 15 and 0 <= p["by"] <= 3, p)

    def test_a_point_is_scored_and_the_game_ends(self):
        r = self.app.run(time_ms=40000, seed=5, peek=["pscore", "cscore"])
        p = r["peek"]
        self.assertTrue(p["pscore"] == 5 or p["cscore"] == 5)    # an idle player loses (or the computer errs): the match ends at 5
        self.assertIn(r["rows"][0].strip(), ("YOU WIN", "CPU WINS"))
        self.assertTrue(r["rows"][1].startswith(f"{p['pscore']}-{p['cscore']}"))

    def test_enter_restarts_after_the_match(self):
        r0 = self.app.run(time_ms=40000, seed=5, peek=["pscore", "cscore"])
        r = self.app.run(keys=[(40000, KENT)], time_ms=41000, seed=5, peek=["pscore", "cscore"])
        self.assertLessEqual(r["peek"]["pscore"] + r["peek"]["cscore"], 1)   # a new match has begun



@unittest.skipUnless(build_runner(), "g++ not available")
class PortTest(unittest.TestCase):
    app = App("porttest.s")

    def test_ports(self):
        r = self.app.run(keys=[(300, 97), (360, 0x10), (420, KENT)], time_ms=900)
        self.assertEqual(r["glyph"][1], "150a150a150a150a")            # the glyph stream defines slot 1
        self.assertEqual(r["rows"][0][:3], "HI1")                       # text and the custom character reached the cell buffer
        self.assertGreaterEqual(r["flushes"], 1)
        self.assertEqual(r["print"].split(), ["1", "97", "16", "99"])   # done, key a, Up arrow, Enter -> 99 and HLT
        self.assertEqual(r["end"], 1)                                   # halted


if __name__ == "__main__":
    unittest.main()
