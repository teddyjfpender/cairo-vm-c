"""Cross-check CASM V2 and migration resource estimates against Rust."""

import argparse
import ctypes as c
import gzip
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from casm import Entry, Felt, KINDS, PORTS, Word, felt, words
from check_fees import Vm


def counters(usage):
    if usage.holes or any(n for i, n in enumerate(usage.builtins)
                          if i not in (PORTS["range_check"], PORTS["poseidon"])):
        raise ValueError("unexpected class hash resources")
    return (usage.steps, usage.builtins[PORTS["range_check"]], usage.blake,
            usage.builtins[PORTS["poseidon"]])


def estimates(raw, lib=None, chained=False):
    """Return the class hash and migration VM counters computed by the C bouncer."""
    if lib is None:
        lib = c.CDLL(str(ROOT / "build/libblockifier.so"))
    estimate = lib.bf_casm_resources_for
    estimate.argtypes = [c.c_int, c.POINTER(Felt), Word, c.POINTER(Entry), Word,
                         c.POINTER(Word), Word, c.POINTER(Vm), c.POINTER(Vm)]
    estimate.restype = c.c_int
    code = words([int(x, 0) for x in raw["bytecode"]])
    shape = raw.get("bytecode_segment_lengths")
    if shape is None or shape == len(code):
        shape = []  # One unsegmented leaf. A singleton list stays a node.
    elif (not isinstance(shape, list) or
          any(type(n) is not int or n < 0 for n in shape) or sum(shape) != len(code)):
        raise ValueError("expected one level of bytecode segments covering the class")
    segments = (Word * len(shape))(*shape)
    entries = []
    for kind, group in raw["entry_points_by_type"].items():
        for row in group:
            builtins = [PORTS[b] for b in row["builtins"]]
            entries.append(Entry(felt(int(row["selector"], 0)), KINDS[kind], row["offset"],
                                 len(builtins), (c.c_int * 12)(*builtins)))
    array = (Entry * len(entries))(*entries)
    current, migration = Vm(), Vm()
    if not estimate(int(chained), code, len(code), array, len(entries), segments, len(shape), current, migration):
        raise ValueError("bf_casm_resources rejected the CASM class")
    return counters(current), counters(migration)


def class_cost(raw, lib=None, chained=False):
    """Return (steps, range checks, Blake opcodes) for a parsed CASM class."""
    current, _ = estimates(raw, lib, chained)
    if current[-1]:
        raise ValueError("unexpected Poseidon charge for a CASM V2 class")
    return current[:3]


def samples():
    # Valid CASM shapes for estimation only. Bytecode is never executed.
    values = (0, 2**63 - 1, 2**63, 2**64, 2**200)
    ports = ["pedersen", "range_check", "bitwise", "ec_op", "poseidon"]
    for n in range(1, 66):
        entries = {kind: [
            {"selector": hex(k), "offset": k % n, "builtins": ports[:k % 6]}
            for k in range((n+i) % 9)] for i, kind in enumerate(KINDS)}
        code = [hex(values[(n+j) % len(values)]) for j in range(n)]
        base = dict(prime=hex(2**251 + 17*2**192 + 1), compiler_version="2.19.0",
                    bytecode=code, hints=[], entry_points_by_type=entries)
        # The all-small case hits one-run exact chains and full final blocks.
        yield dict(base, bytecode=["0x1"] * n)
        yield dict(base, bytecode=["0x1"] * (n - 1) + [hex(2**63)])
        yield base
        yield dict(base, bytecode_segment_lengths=[n])
        yield dict(base, bytecode_segment_lengths=[1] * n)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("oracle", type=Path, help="the compiled Rust fees oracle")
    parser.add_argument("classes", type=Path, nargs="*", help="additional CASM JSON files")
    parser.add_argument("--chained-os", action="store_true")
    args = parser.parse_args()
    fixtures = sorted([*ROOT.glob("signed/*.casm.json.gz"), *ROOT.glob("fixtures/*.casm.json.gz")])
    cases = [json.loads(gzip.decompress(p.read_bytes())) for p in fixtures]
    cases.extend(json.loads(p.read_bytes()) for p in args.classes)
    cases.extend(samples())
    lines = "\n".join(map(json.dumps, cases))
    output = subprocess.check_output([args.oracle.resolve(), "--class-cost"],
                                     input=lines, text=True)
    lib = c.CDLL(str(ROOT / "build/libblockifier.so"))
    for i, (raw, line) in enumerate(zip(cases, output.splitlines(), strict=True)):
        current, migration = estimates(raw, lib, args.chained_os)
        expected = tuple(map(int, line.split()))
        if current + migration != expected:
            raise ValueError((i, current, migration, expected))
    print(f"{len(cases)} CASM V2 and migration resource estimates matched Rust Blockifier")


if __name__ == "__main__":
    main()
