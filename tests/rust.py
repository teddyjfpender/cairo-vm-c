#!/usr/bin/env python3
"""Live, raw CPU differential against the public cairo-vm 4.0.0 crate."""
import argparse
from collections import Counter
from itertools import islice
import json
import os
from pathlib import Path
import random
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests")]
import vm
from lean import hairy_cairo
from lean_home import home

SEED = 218
WORDS = [int(x, 16) for x in (ROOT / "bench/real.words").read_text().splitlines()]


def felt(n):
    return {"felt": str(n)}


def ptr(seg, offset):
    return {"ptr": [seg, offset]}


def encode(flags, dst=0, op0=-1, op1=1):
    return (flags << 48) + ((op1 + 32768) << 32) + ((op0 + 32768) << 16) + dst + 32768


def scenario(program, data, steps=1, ap=None):
    if ap is None:
        ap = len(data[0])
    return dict(program=list(map(str, program)), data=data, ap=ap, fp=ap,
                extensions=[True] * 3, steps=steps, strict_v4=True)


def packed(rng):
    return sum(rng.randrange(2**31 - 1) << shift for shift in (0, 36, 72, 108))


def cases(count):
    # These reference fixtures are originally 3.2 inputs. Retain the exact
    # input, but do not require a public output after a new v4 rejection.
    fixtures = home() / "fixtures/reference/inputs"
    paths = sorted(fixtures.glob("*.json"))
    if not paths:
        raise RuntimeError(f"no reference inputs found in {fixtures}")
    for path in paths:
        case = json.loads(path.read_text())
        case.update(strict_v4=True, public_output=[])
        yield path.name, case
    for name, case, _ in hairy_cairo():
        case.update(strict_v4=True)
        yield name, case
    for n in [0, 1, 2, 8, 31, 128, 1024]:
        stack = [felt(n), felt(2), felt(3), ptr(1, 0), ptr(0, len(WORDS))]
        for budget in [0, 1, 8*n+2, 8*n+4]:
            yield f"recur-{n}-{budget}", scenario(WORDS, [stack], budget)
    rng = random.Random(SEED)
    for i in range(count):
        # A mixed program where all reads refer to known cells. Some
        # programs fail on a final illegal encoding or inconsistent write.
        n = rng.randint(1, 24)
        program = []
        for _ in range(n):
            op0, op1 = -rng.randint(1, 4), -rng.randint(1, 4)
            if rng.getrandbits(1):
                program += [encode(rng.choice((0x4824, 0x4844)), op0=op0), rng.randrange(vm.P)]
            else:
                program.append(encode(rng.choice((0x4830, 0x4850)), op0=op0, op1=op1))
        if i % 4 == 1:
            program += [0]
            n += 1
        if i % 4 == 2:
            program += [encode(0x4007, -1), vm.P-1]
            n += 1
        stack = [felt(rng.randrange(vm.P)) for _ in range(4)]
        yield f"mixed-{i}", scenario(program, [stack], n)

        # Inverse deduction. One addend or factor is absent.
        x, y = rng.randrange(1, vm.P), rng.randrange(1, vm.P)
        data = [felt(x), felt(y), felt((x+y if i & 1 else x*y) % vm.P)]
        data[(i >> 1) & 1] = None
        operation = encode(0x4030 if i & 1 else 0x4050, -1, -3, -2)
        yield f"deduce-{i}", scenario([operation], [data])

        # Pointer addition, a double dereference, and a copied value.
        off = rng.randrange(1, 15)
        delta = rng.randint(-off, 15-off)
        second = [felt(rng.randrange(vm.P)) for _ in range(16)]
        program = [encode(0x4824), delta % vm.P, encode(0x4800, op1=0)]
        yield f"deref-{i}", scenario(program, [[ptr(2, off)], second], 2)

        # Packed arithmetic executes the real extension in both engines.
        operation = encode((3 << 15) | (0x4830 if i & 1 else 0x4850), op1=-2)
        yield f"packed-{i}", scenario([operation], [[felt(packed(rng)), felt(packed(rng))]])
        if i % 4 == 0:
            ext = "blake" if i % 8 else "blake-finalize"
            case = json.loads((fixtures / (ext + ".json")).read_text())
            case.update(strict_v4=True)
            case["data"][0][1] = felt(rng.randrange(1 << 32))
            case["data"][1] = [felt(rng.randrange(1 << 32)) for _ in range(8)]
            case["data"][2] = [felt(rng.randrange(1 << 32)) for _ in range(16)]
            yield f"{ext}-{i}", case


def error_kind(error):
    # Variant spellings from the pinned crate. Fail on any unmapped diagnostic.
    if error is None:
        return None
    variant = error.split("(", 2)
    name = variant[0]
    if name in ("Math", "Memory"):
        name += "(" + variant[1]
    return {
        "GenericInstruction": "invalid_instruction",
        "InvalidOp1Reg": "invalid_instruction",
        "InvalidOpcodeExtension": "invalid_instruction",
        "InvalidInstructionEncoding": "invalid_instruction",
        "DiffAssertValues": "assertion_failed",
        "Math(QM31UnreducedError": "invalid_operand",
        "Memory(InconsistentMemory": "conflicting_write",
    }[name]


def compare(name, case, expected, fast, assigned=False):
    observed = vm.run(case, fast, assigned=assigned)
    # A rejected Rust instruction can try to write an earlier missing
    # result before checking a conflict or operand. A frozen witness
    # rejects the first missing cell. Still require the exact prefix,
    # memory, and rejection, and count this diagnostic change separately.
    frozen_hole = (assigned and observed["error"] == "missing_cell" and
                   (name, error_kind(expected["error"])) in {
                       ("assigned-blake-write-conflict.json", "conflicting_write"),
                       ("assigned-qm31-unreduced.json", "invalid_operand")})
    if not frozen_hole and error_kind(expected["error"]) != observed["error"]:
        raise AssertionError(f"{name} fast={fast}: Rust {expected['error']}, C {observed['error']}")
    for key in ("registers", "memory"):
        rust, c = expected[key], observed[key]
        if rust != c:
            for i in range(min(len(rust), len(c))):
                if rust[i] == c[i]:
                    continue
                if key == "memory":
                    for j, (a, b) in enumerate(zip(rust[i], c[i])):
                        if a != b:
                            raise AssertionError(f"{name} fast={fast}: {key}[{i}:{j}] {a} != {b}")
                    raise AssertionError(f"{name} fast={fast}: segment {i} length {len(rust[i])} != {len(c[i])}")
                raise AssertionError(f"{name} fast={fast}: {key}[{i}] {rust[i]} != {c[i]}")
            raise AssertionError(f"{name} fast={fast}: {key} length {len(rust)} != {len(c)}")

    if observed["done"] != len(expected["registers"]) - 1:
        raise AssertionError(f"{name}: different number of committed steps")
    if fast and not assigned:
        # A traced run alone never reaches the untraced class dispatcher.
        # Reuse only its Rust-checked observation. Start every VM afresh.
        terminal = dict(observed, registers=observed["registers"][-1:])
        if vm.run(case, fast=True, trace_enabled=False, hinted=True) != terminal:
            raise AssertionError(f"{name}: live class prefix, error or memory differs from Rust")
        if hasattr(vm.lib, "cvm_observe_hinted"):
            if vm.run(case, fast=True, hinted=True) != observed:
                raise AssertionError(f"{name}: interior class rows differ from Rust")
    return observed["error"]


def main():
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--oracle", type=Path, default=target / "release/oracle")
    parser.add_argument("--count", type=int, default=256, help="seeded random groups")
    args = parser.parse_args()
    if args.count < 0:
        parser.error("count must be nonnegative")
    counts = Counter()
    inputs = cases(args.count)
    while batch := list(islice(inputs, 64)):
        raw = "".join(json.dumps(case) + "\n" for _, case in batch)
        output = subprocess.run([args.oracle], input=raw, text=True, stdout=subprocess.PIPE,
                                check=True, timeout=60).stdout
        for (name, case), row in zip(batch, output.splitlines(), strict=True):
            expected = json.loads(row)
            for fast in (False, True):
                compare(name, case, expected, fast)
            # Supply the Rust terminal witness, but no register after the
            # original entry. The CPU must reproduce the complete prefix
            # without writing a missing operand, even on failed executions.
            replay = dict(case, data=expected["memory"][1:])
            errors = [compare("assigned-"+name, replay, expected, fast, assigned=True)
                      for fast in (False, True)]
            if errors[0] != errors[1]:
                raise AssertionError(f"{name}: frozen diagnostics {errors}")
            if errors[0] != error_kind(expected["error"]):
                print("assigned diagnostic", name, error_kind(expected["error"]), errors[0])
                counts["frozen_missing_diagnostic"] += 1
            counts["class"] += 1
            counts["assigned"] += 1
            counts["cases"] += 1
            counts["rejections"] += int(expected["error"] is not None)
            counts["steps"] += len(expected["registers"]) - 1
    print("Rust v4 vs C reference and fast, strict v4:", dict(counts))


if __name__ == "__main__":
    main()
