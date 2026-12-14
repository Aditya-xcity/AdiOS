"""Assembler unit tests, and cross-language runs: tools/asm.py (Python) output executed by the C++ CPU."""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import asm

RUNNER = ROOT / "build" / "cpu_run.exe"


def build_runner():
    gpp = shutil.which("g++")
    if not gpp:
        return False
    RUNNER.parent.mkdir(exist_ok=True)
    k = ROOT / "firmware" / "adios" / "src"
    r = subprocess.run([gpp, "-std=c++11", "-DADIOS_CPU=1", f"-I{k / 'kernel'}", f"-I{k / 'config'}",
                        str(ROOT / "tests/host/cpu_run.cpp"), str(k / "kernel/cpu.cpp"), "-o", str(RUNNER)])
    return r.returncode == 0


def run_source(text, base=0x0100):
    mem, syms = asm.assemble(text, base)
    org, data = asm.image(mem)
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as f:
        f.write(data)
        name = f.name
    r = subprocess.run([str(RUNNER), name, hex(org)], capture_output=True, text=True)
    return r.stdout


class AsmUnit(unittest.TestCase):
    def test_encodings(self):
        def bytes_of(src):
            mem, _ = asm.assemble(src, 0)
            return asm.image(mem)[1]
        self.assertEqual(bytes_of("LDI A, 5"), bytes([0x10, 5]))
        self.assertEqual(bytes_of("ldi c, 0xFF"), bytes([0x12, 0xFF]))
        self.assertEqual(bytes_of("MOV C, B"), bytes([0x20 + 2 * 3 + 1]))
        self.assertEqual(bytes_of("MOV A, A"), bytes([0x20]))
        self.assertEqual(bytes_of("LXI 0x1234"), bytes([0x14, 0x34, 0x12]))
        self.assertEqual(bytes_of("ADD C"), bytes([0x42]))
        self.assertEqual(bytes_of("CMP B"), bytes([0x55]))
        self.assertEqual(bytes_of("PUSH C"), bytes([0x7C]))
        self.assertEqual(bytes_of("POP A"), bytes([0x7E]))
        self.assertEqual(bytes_of("OUT 4"), bytes([0xA0, 4]))
        self.assertEqual(bytes_of("LDI A, 'x'"), bytes([0x10, ord('x')]))
        self.assertEqual(bytes_of("LDI A, -1"), bytes([0x10, 0xFF]))

    def test_labels_org_data(self):
        mem, syms = asm.assemble("""
            .org 0x200
        start: JMP later     ; forward reference
               NOP
        later: .db 1, 'a', "hi;there", 0
               .dw 0x1234 ; trailing comment with "quote
        """, 0)
        self.assertEqual(syms["start"], 0x200)
        self.assertEqual(syms["later"], 0x204)
        org, data = asm.image(mem)
        self.assertEqual(org, 0x200)
        self.assertEqual(data, bytes([0x70, 0x04, 0x02, 0x00, 1, ord('a')]) + b"hi;there" + bytes([0, 0x34, 0x12]))

    def test_gaps_are_zero(self):
        mem, _ = asm.assemble(".org 0x10\n.db 1\n.org 0x14\n.db 2", 0)
        self.assertEqual(asm.image(mem), (0x10, bytes([1, 0, 0, 0, 2])))

    def test_errors_carry_line_numbers(self):
        for src, frag in [("FROB A", "unknown mnemonic"), ("LDI D, 1", "register"), ("LDI A, 256", "range"), ("LDI A, nosuch", "unknown symbol"),
                          ("x: NOP\nx: NOP", "duplicate"), ("JMP 70000", "range"), ("ADD", "register"), ("HLT 1", "no operand"),
                          ("MOV A, 5", "two registers"), (".db 300", "range"), ("LXI", "one address")]:
            with self.assertRaises(asm.AsmError) as cm:
                asm.assemble(src, 0)
            self.assertIn(frag, str(cm.exception))
            self.assertIn("line", str(cm.exception))

    def test_program_may_not_run_past_the_address_space(self):
        with self.assertRaises(asm.AsmError):
            asm.assemble(".org 0xFFFF\nNOP\nNOP", 0)


@unittest.skipUnless(shutil.which("g++"), "g++ not available")
class CrossRun(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert build_runner(), "could not build the CPU runner"

    def prog(self, name):
        return (ROOT / "programs" / "cpu" / name).read_text()

    def test_multiply(self):
        self.assertEqual(run_source(self.prog("mul.s")), "143\n[end 1 after 38 instructions]\n")

    def test_fibonacci(self):
        a, b, want = 0, 1, ""
        while True:
            want += f"{a}\n"
            if a + b > 255:
                break
            a, b = a + b, a
        out = run_source(self.prog("fib.s"))
        self.assertTrue(out.startswith(want), out)

    def test_hello_string_call_led(self):
        out = run_source(self.prog("hello.s"))
        self.assertTrue(out.startswith("Hello, AdiCPU\n[led3=1][led3=0]"), out)

    def test_alu_stack_shift(self):
        out = run_source(self.prog("alu.s"))
        self.assertEqual(out.split("[end")[0].split(), ["44", "200", "8", "56", "199", "142", "71", "72", "70", "1"])


if __name__ == "__main__":
    unittest.main()
