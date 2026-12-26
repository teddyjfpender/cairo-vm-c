"""Copy the constants and test vectors that make check reads from the Lean model.

    python3 -B tests/vectors/extract.py          compare with CAIRO_VM_LEAN
    python3 -B tests/vectors/extract.py --write  copy them again
"""
import argparse
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from lean_home import home

PARTS = {
    "Pedersen": [r"def curve .*?\n\s*0x\w+", r"def \w+ : Point := mkPoint\s+0x\w+\s+0x\w+",
                 r"#guard \(hash \w+\s+\w+\).val ==\s*0x\w+"],
    "EcOp": [r"def \w+ : Coords :=\s*\(0x\w+,\s*0x\w+\)", r"preset,generator,34.*?some\s*\(\d+,\s*\d+\)"],
    "Keccak": [r"def (?:zeroPermuted|twicePermuted) :.*?\]", r"#guard \(permute [^\n]*?\.val ==\s*0x\w+"],
    "Poseidon": [r"def (?:opening|partialKeys|closingKey|closing) :.*?\n\n", r"#guard permute ⟨[^⟩]*⟩ =\s*⟨[^⟩]*⟩"],
    "Ecdsa": [r"def keyVector : Felt := 0x\w+", r"def sigVector : Signature :=\s*⟨0x\w+,\s*0x\w+⟩",
              r"#guard \(verify keyVector \d+ sigVector\)\.toOption == some \w+"],
}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--write", action="store_true")
    write = p.parse_args().write
    for name, patterns in PARTS.items():
        text = (home() / f"CairoVM/Builtins/{name}.lean").read_text()
        spans = sorted(m.span() for part in patterns for m in re.finditer(part, text, re.S))
        assert spans, name
        body = f"-- Extracts of CairoVM/Builtins/{name}.lean, made by extract.py. Not a module.\n\n"
        body += "".join(text[a:b].rstrip() + "\n\n" for a, b in spans)
        target = HERE / f"{name}.lean"
        if write:
            target.write_text(body)
        assert target.read_text() == body, f"{target} differs from the Lean model"
    print(f"{len(PARTS)} extracts match the Lean model")


if __name__ == "__main__":
    main()
