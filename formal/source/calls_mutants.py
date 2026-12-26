"""A successful check must reject each semantic mutation of the C kernel."""
import os
from pathlib import Path
import subprocess
from shutil import copy
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
FAULTS = {
    "src/journal.h": {
        "lose high limb": ("dst->limb[3] = src->limb[3];", "dst->limb[3] = src->limb[2];"),
        "resurrect absent slot": ("p->used = u->used;", "p->used = 1;"),
        "retain events": ("*events = m.emitted;", "*events = *events;"),
        "swap messages and events": ("*sent = m.sent;", "*sent = m.emitted;"),
        "undo a successful call": ("if (!failed) return 0;", "if (failed) return 0;"),
    },
    "src/gas.h": {
        "off-by-one refund": ("left-raw <= entry", "left-raw < entry"),
        "charge what is not there": ("if (left < price)", "if (left+1 < price)"),
        "charge a rejected call": ("*gas = left-price;", "*gas = 0;"),
        "give away the prepaid part": ("return base-prepaid+item*n;", "return base+item*n;"),
    },
}


def main():
    with TemporaryDirectory() as directory:
        for file in ["formal/source/calls_verifast.c", *FAULTS]:
            copy(ROOT / file, directory)
        cmd = [os.environ.get("VERIFAST", "verifast"), "-target", "Linux64", "-c",
               "-I", directory, "-I", "include", "-I", "src",
               str(Path(directory) / "calls_verifast.c")]
        subprocess.run(cmd, cwd=ROOT, check=True)
        for file, faults in FAULTS.items():
            candidate = Path(directory) / Path(file).name
            original = candidate.read_text()
            for fault, (old, new) in faults.items():
                if original.count(old) != 1:
                    raise ValueError(f"mutation site changed for {fault}")
                candidate.write_text(original.replace(old, new))
                check = subprocess.run(cmd, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                                       stderr=subprocess.STDOUT)
                if (check.returncode != 1 or "error:" not in check.stdout
                        or "Parse error" in check.stdout
                        or "Verifying function" not in check.stdout):
                    raise RuntimeError(f"{fault} did not fail during verification\n{check.stdout}")
                print(f"rejected: {fault}")
            candidate.write_text(original)


if __name__ == "__main__":
    main()
