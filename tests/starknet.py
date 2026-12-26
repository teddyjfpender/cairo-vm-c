"""Run a contract compiled from Cairo as Starknet runs it. See starknet/README.md."""
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
HERE = ROOT/"tests/starknet"
sys.path.insert(0, str(ROOT/"tools"))
from casm import translate  # noqa: E402

BUILTINS = {"range_check": 2, "range_check96": 3, "bitwise": 4, "pedersen": 5, "poseidon": 6,
            "ec_op": 7, "segment_arena": 9, "add_mod": 11, "mul_mod": 12}
KINDS = {"EXTERNAL": 1, "CONSTRUCTOR": 2, "L1_HANDLER": 3}


def felt(x):
    return hex(sum(int(limb) << 64*i for i, limb in enumerate(x.limb)))


def class_text(casm):
    """The compiled class as numbers that starknet.c can read with scanf."""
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


def main():
    program = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT/"build/starknet"
    casm = json.loads((HERE/"given.casm.json").read_text())
    expected = (HERE/"expected.txt").read_text().split("\n", 1)[1]      # without the comment
    subprocess.run([program], input=class_text(casm)+expected, text=True, check=True)


if __name__ == "__main__":
    main()
