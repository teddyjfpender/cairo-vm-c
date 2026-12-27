#!/usr/bin/env python3
"""Write a compiled class as numbers that C reads without a JSON parser:

    python3 tools/casm_text.py contract.casm.json > contract.class

examples/read_class.c reads it. Run make first: the library knows the hints."""
import json
from pathlib import Path
import sys

if not (Path(__file__).resolve().parents[1]/"build/libcvm.so").exists():
    sys.exit("casm_text.py needs the library: run make in the folder of cairo-vm-c first")
from casm import translate  # noqa: E402

BUILTINS = {"range_check": 2, "range_check96": 3, "bitwise": 4, "pedersen": 5, "poseidon": 6,
            "ec_op": 7, "segment_arena": 9, "add_mod": 11, "mul_mod": 12}     # CvmBuiltin
KINDS = {"EXTERNAL": 1, "CONSTRUCTOR": 2, "L1_HANDLER": 3}


def felt(x):
    return hex(sum(int(limb) << 64*i for i, limb in enumerate(x.limb)))


def class_text(casm):
    code = casm["bytecode"]
    lines = [f"code {len(code)}", *code]
    hints = [translate(pc, item) for pc, items in casm["hints"] for item in items]
    lines.append(f"hints {len(hints)}")
    for h in hints:
        args = [f"{x.kind} {x.a.fp} {x.a.offset} {x.b.fp} {x.b.offset} {felt(x.imm)}" for x in h.args]
        out = [f"{x.fp} {x.offset}" for x in h.out]
        lines.append(" ".join([str(h.pc), str(h.kind), *args, *out]))
    entries = [(KINDS[kind], e) for kind, all in casm["entry_points_by_type"].items() for e in all]
    lines.append(f"entries {len(entries)}")
    for kind, e in entries:
        builtins = [BUILTINS[name] for name in e["builtins"]]
        lines.append(" ".join(map(str, [kind, e["selector"], e["offset"], len(builtins), *builtins])))
    return "\n".join(lines)+"\n"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: casm_text.py CASM.json")
    sys.stdout.write(class_text(json.loads(Path(sys.argv[1]).read_text())))
