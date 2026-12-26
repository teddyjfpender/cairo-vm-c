"""A successful check must reject each semantic mutation of the C kernel."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / sys.argv[1]  # the Makefile names it
FAULTS = {
    "lose high limb": ("dst->limb[3] = src->limb[3];", "dst->limb[3] = src->limb[2];"),
    "resurrect absent slot": ("p->used = u->used;", "p->used = 1;"),
    "retain events": ("*events = m.emitted;", "*events = *events;"),
    "swap messages and results": ("*sent = m.sent;", "*sent = m.returned;"),
    "drop child work on CPU error": ("!assertion || !*panic", "!assertion"),
    "off-by-one refund": ("left-raw <= 10000", "left-raw < 10000"),
    "charge rejected child": ("*gas = request;", "*gas = 0;"),
}


def main():
    original = SOURCE.read_text()
    with TemporaryDirectory() as directory:
        candidate = Path(directory) / SOURCE.name
        entry = Path(directory) / "calls_verifast.c"
        entry.write_text((ROOT / "formal/source/calls_verifast.c").read_text())
        cmd = [os.environ.get("VERIFAST", "verifast"), "-target", "Linux64", "-c",
               "-I", directory, "-I", "include", "-I", str(SOURCE.parent),
               str(entry)]
        candidate.write_text(original)
        subprocess.run(cmd, cwd=ROOT, check=True)
        for fault, (old, new) in FAULTS.items():
            if original.count(old) != 1:
                raise ValueError(f"mutation site changed for {fault}")
            candidate.write_text(original.replace(old, new))
            check = subprocess.run(cmd, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT)
            if (check.returncode != 1 or "error:" not in check.stdout
                    or "Parse error" in check.stdout or "Verifying function" not in check.stdout):
                raise RuntimeError(f"{fault} did not fail during verification\n{check.stdout}")
            print(f"rejected: {fault}")


if __name__ == "__main__":
    main()
