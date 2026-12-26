"""Exercise assigned-mode error precedence against Execution.Base.step.

    lake build CairoVM.Execution.Base CairoVM.Trace.Types
    python3 tests/lean_assigned_errors.py

These are raw CPU boundary tests. Some registers intentionally exceed the
narrower 47-bit assigned JSONL profile. Both C engines must preserve all memory
and expose exactly the successful prefix of the Lean execution.
"""
import argparse
from collections import Counter
import ctypes as c
from itertools import product
import json
from pathlib import Path
import subprocess
import tempfile

import lean
from lean import vm, instruction as ins


def cell(x):
    if x is None:
        return None
    return {"ptr": list(x)} if isinstance(x, tuple) else {"felt": str(x)}


def case(words, stack, *, ap=2, fp=2, steps=1, extra=(), cost=None):
    s = dict(program=list(map(str, words)), steps=steps, ap=ap, fp=fp,
             data=[list(map(cell, stack)), list(map(cell, extra))], extensions=[False] * 3)
    if cost is not None:
        s["cost_ptr"] = list(cost)
    return s


def cases():
    # A missing [ap] wins over a non-pointer [ap-1]. A bad address
    # calculation for op0, however, precedes that same missing cell.
    yield "missing destination before indirect source", case([ins(0x4800, 0, -1, 0)], [None, 7, None])
    yield "invalid op0 before missing destination", case([ins(0x4800, 0, -3, 0)], [])
    yield "bad dst before missing op0", case([ins(0x4800, -3, 0, 0)], [])
    yield "missing op0 before invalid op1", case([ins(0x480a, 0, -1, -3)], [0, None, 4])
    yield "missing dst before invalid op1", case([ins(0x480a, 0, -1, -3)], [0, 7])
    yield "unassigned immediate", case([ins(0x4806)], [0, 7, 1])
    yield "immediate in program suffix", case([ins(0x4806)], [0, 7, (2, 0)], cost=(2, 0))
    yield "suffix indirect", case([ins(0x4800, 0, -1, 0)], [0, (0, 1), (2, 0)], cost=(2, 0))
    yield "decoder before operands", case([2**65], [])
    yield "extension before operands", case([ins(0x8008)], [])
    # PC := [fp-1] is also malformed here because the source is a felt.
    yield "AP overflow before malformed jump", case([ins(0x88b, -1, -1, -1)],
                                                    [0, 1], ap=vm.MAX_WORD)
    yield "untaken branch ignores negative target", case([ins(0x206), vm.P - 1], [0, 7, 0])
    ret = ins(0x208b, -2, -1, -1)
    program = [ins(0x4806), 7, ins(0x4806), 8, ret]
    for final in (None, 0, 7, 8, (2, 0)):
        for steps in range(5):
            yield f"prefix/{final}/{steps}", case(program, [0, (2, 0), 7, final], steps=steps)
    yield "assigned call and return", case([ins(0x1104, 0, 1), 2, ret],
                                           [0, (2, 0), (1, 2), (0, 2)], steps=3)
    values = [None, 0, 1, 2**64, vm.P - 1, (0, 0), (1, 0), (2, 0), (2, vm.MAX_WORD)]
    for a, b in product(values, repeat=2):
        # Simultaneous holes, malformed addresses, type errors and assertion
        # failures. The candidate may not deduce or write an absent operand.
        for off in (-1, 0, 1):
            yield f"indirect/{a}/{b}/{off}", case([ins(0x4800, 0, -1, off)],
                                                   [0, a, b], extra=[1])
        yield f"ret/{a}/{b}", case([ret], [a, b])
        yield f"call/{a}/{b}", case([ins(0x1104, 0, 1), 0], [0, 0, a, b])
        yield f"branch/{a}/{b}", case([ins(0x206), vm.P - 1], [0, a, b])
        for op in (0x4824, 0x4844):
            yield f"arithmetic/{op}/{a}/{b}", case([ins(op), 1], [0, a, b])
        yield f"alias/{a}/{b}", case([ins(0x4812, 0, -1, 0)], [0, a, b])
    for r in (0, 1, 2, 2**63-1, 2**63, vm.MAX_WORD - 1, vm.MAX_WORD):
        for off in (-32768, -1, 0, 1, 32767):
            yield f"AP/{r}/{off}", case([ins(0x4812, off, -1, off)], [0, 1, 2], ap=r)
            yield f"FP/{r}/{off}", case([ins(0x480a, 0, -1, off)], [0, 1, 2], fp=r)
        yield f"advance/{r}", case([ins(0x407, -1), 2], [0, (2, 0)], ap=r)


def run(s, fast, traced):
    image = [cell(int(x)) for x in s["program"]]
    words = (vm.Felt * len(image))(*(vm.Felt.parse(w) for w in s["program"]))
    if "cost_ptr" in s:
        image.append({"ptr": s["cost_ptr"]})
    cells = [image, *s["data"]]
    caps = (vm.Word * len(cells))(*(len(seg) + 4 for seg in cells))
    p = vm.program(words, len(words))
    if not p:
        raise MemoryError("program")
    handle = vm.new(p, caps, len(cells), 0)
    try:
        if not handle:
            raise MemoryError("VM")
        vm.load(s["data"], handle)
        if "cost_ptr" in s and vm.write(handle, vm.Addr(0, len(words)), vm.Value.parse(image[-1])):
            raise ValueError("failed to load suffix")
        vm.assigned_only(handle, 1)
        vm.require_v4(handle, 1)
        vm.start(handle, vm.Regs(vm.Addr(0, 0), s["ap"], s["fp"]))
        done = vm.Word()
        trace = (vm.Regs * s["steps"])() if traced else None
        rc = vm.execute(handle, s["steps"], None, trace, c.byref(done), fast)
        rows = [trace[i].row() for i in range(done.value)] if traced else []
        rows.append(vm.regs(handle).row())
        for seg, expected in enumerate(cells):
            used = max((i + 1 for i, x in enumerate(expected) if x is not None), default=0)
            got = [vm.read(handle, vm.Addr(seg, i)).export() for i in range(vm.size(handle, seg))]
            if got != expected[:used]:
                raise AssertionError(f"assigned mode changed segment {seg}")
        return vm.error(rc).decode() if rc else None, done.value, rows
    finally:
        vm.free(handle)
        vm.release(p)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--lean-bin", help="Lean executable in a configured environment")
    args = p.parse_args()
    batch = list(cases())
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "inputs.jsonl"
        with path.open("w") as stream:
            for _, s in batch:
                print(json.dumps(lean.request(s)), file=stream)
        proc = subprocess.run(command + ["--run", lean.BASE / "tools/lean_assigned_errors.lean", path],
                              cwd=lean.ROOT, stdout=subprocess.PIPE, text=True)
        if proc.returncode:
            raise RuntimeError(proc.stdout[-2000:] or "Lean assigned oracle failed")
    verdicts = Counter()
    for (name, s), raw in zip(batch, proc.stdout.splitlines(), strict=True):
        error, rows = json.loads(raw)
        kind = None if error is None else lean.LEAN_ERRORS[error.split()[0].split(".")[-1]]
        verdicts[kind or "executed"] += 1
        for fast, traced in [(False, True), (True, True), (True, False)]:
            actual = run(s, fast, traced)
            expected = kind, len(rows) - 1, rows if traced else rows[-1:]
            if actual != expected:
                raise AssertionError(f"{name} {fast=} {traced=}: C {actual}, Lean {expected}")
    print(f"Lean assigned boundary matched {len(batch)} cases {dict(verdicts)}")


if __name__ == "__main__":
    main()
