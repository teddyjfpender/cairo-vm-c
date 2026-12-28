"""Compare both Blood interpreters with strict-v4 cvm_run on the same finite prefixes.

Build the shared C library and build/blood-vm, then run
python3 -B blood/parity.py. Each case checks errors, steps, registers, stack
extent and every cell, including holes and committed writes before a failure.
"""
import argparse
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from random import Random
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import vm  # ctypes declarations for include/cvm.h

P = vm.P
PUSH, COPY, INDIRECT = 0x480680017FFF8000, 0x48127FFF7FFF8000, 0x480080007FFF8000
ADD, MUL = 0x48307FFE7FFF8000, 0x48507FFE7FFF8000
CALL, RET = 0x1104800180018000, 0x208B7FFF7FFF7FFE
JUMP, JNZ, ADD_AP = 0x010780017FFF7FFF, 0x020680017FFF7FFF, 0x040780017FFF7FFF


@dataclass
class Case:
    name: str
    code: list
    stack: tuple = (1, 2)  # int -> felt, (segment, offset) -> pointer, None -> hole
    steps: int = 1
    cap: int = 16
    ap: int = 2
    fp: int = 2


def cases(stress=False):
    recur = [int(s, 16) for s in (ROOT / "bench/real.words").read_text().split()]
    for steps in range(22):  # all prefixes through two recursive calls, returns and a fetch past the end
        yield Case("recur", recur, (2, 2, 3, (1, 0), (0, 14)), steps, 21, 5, 5)

    for word in (0, 1 << 65, 1 << 128, P - 1, PUSH ^ 1 << 32, PUSH | 1 << 51):
        yield Case("invalid encoding or v4 form", [word, 7])
    for word in (0x8010800080008000, 0x10010800080008000, ADD | 3 << 63):
        yield Case("disabled extension", [word])
    yield Case("truncated immediate", [PUSH])
    yield Case("program write past end", [PUSH], (1, 2, 7))
    yield Case("assertion after committed writes", [PUSH, 9, COPY, COPY], (1, 2, None, None, 8), 3)
    yield Case("capacity inside a batch", [ADD] * 8, steps=8, cap=6)
    add_imm = 0x482480017FFF8000
    yield Case("different immediates", [add_imm, 2, add_imm, 3, add_imm, 3], steps=3)
    yield Case("cut batch short", [add_imm, P - 1] * 8, steps=5)
    yield Case("hole before destination", [PUSH, 5], ap=6)
    yield Case("dummy op0 absent", [PUSH, 5], (1, None))
    yield Case("alias dst and op1", [COPY - 1])
    yield Case("alias two unknowns", [COPY - 1], (1, None), fp=1)
    yield Case("alias two inputs", [MUL + (1 << 32)], (0, P - 1))
    yield Case("copy backwards", [COPY], (2, None, 7), fp=1)

    for op in (ADD, MUL):
        for stack in ((3, 4), (None, 4, 7), (4, None, 7), (None, 0, 0), (0, None, 1),
                      ((1, 4), P - 2), (3, (1, 0)), ((1, 3), (0, 4)), ((0, 0), P - 1),
                      ((1, vm.MAX_WORD), 1), ((1, 9), None, (1, 4)), (None, (0, 2), (1, 3))):
            yield Case("equation", [op], stack)
    for stack in ((5, (1, 0)), (7, (0, 0)), (5, 0), (1, None), (1, (1, 4), 6),
                  (7, (1, 2)), (1, (1, 20), 5)):
        yield Case("indirect load or deduction", [INDIRECT], stack)

    yield Case("call with an empty stack", [CALL, 2, RET], (), 2, 2, 0, 0)
    yield Case("relative call with one free cell", [CALL, 2], cap=3)
    yield Case("relative call wrong return", [CALL, 2], (1, 2, None, (0, 3)))
    yield Case("relative call target underflow", [CALL, P - 1])
    yield Case("absolute call and return", [0x10907FFF80018000, RET], (1, (0, 1)), 2)
    yield Case("return to stack code", [RET], (2, (1, 2), PUSH, 7), 2, ap=4)
    yield Case("return to non-instruction pointer", [RET], (2, (1, 1)), 2)
    yield Case("return FP too wide", [RET], (1 << 64, (0, 3)))
    yield Case("AP offset underflow", [ADD], ap=1)
    yield Case("AP increment overflow", [PUSH | 1 << 48, 7], ap=vm.MAX_WORD)
    yield Case("positive offset overflow", [PUSH + 1, 7], ap=vm.MAX_WORD)
    yield Case("absolute jump", [0x00937FFF7FFF7FFF, 0, PUSH, 9], (1, (0, 2)), 2)
    yield Case("absolute jump to felt", [0x00937FFF7FFF7FFF])
    yield Case("indirect absolute jump", [0x00817FFF7FFF7FFF], ((0, 1), (1, 1)))
    yield Case("FP offset underflow", [COPY], fp=0)
    for delta in (0, 1, P - 2, P - 3, 1 << 64):
        yield Case("AP += imm", [ADD_AP, delta])
    for cond in (0, 1, (1, 0), 1 << 128):
        yield Case("conditional jump", [JNZ, 4, PUSH, 3, PUSH, 5], (0, cond), 2)
    yield Case("inverse with wide divisor", [MUL], (None, P - 11, 1 << 251))
    yield Case("AP += pointer", [0x040B7FFF7FFF7FFF], (1, (1, 4)))
    for cond in (0, 1):
        yield Case("conditional jump with AP++", [JNZ | 1 << 59, 4], (0, cond))
    yield Case("count down", [add_imm, P - 1, JNZ, P - 2], (0, 3), 6)
    yield Case("relative loop", [ADD, JUMP, P - 1], steps=24)

    rng = Random(8519)
    for i in range(24):
        code = []
        for _ in range(25):
            op = rng.choice((PUSH, COPY, ADD, MUL))
            code.append(op)
            if op == PUSH:
                code.append(rng.randrange(P))
        yield Case(f"mixed {i}", code, (rng.randrange(P), rng.randrange(P)), 25, 27)

    if stress:
        yield from generated()


def generated():
    rng = Random(204)
    seeds = [0, 1, 2, 3, 4, 7, None, None, (0, 1), (1, 0), (1, 2), (1, 3),
             P - 1, P - 2, 1 << 64, vm.MAX_WORD]
    # Vary offsets and flags independently, so both valid and malformed forms reach the decoder.
    for i in range(1600):
        word = rng.choice([PUSH, COPY, ADD, MUL, JUMP, JNZ, CALL, RET, INDIRECT,
                           0x10907FFF80018000, 0x00937FFF7FFF7FFF, 0x00817FFF7FFF7FFF,
                           0x040B7FFF7FFF7FFF, 0x482480017FFF8000])
        if rng.random() < 0.15:
            word ^= 1 << rng.randint(48, 66)
        for shift in (0, 16, 32):
            if rng.random() < 0.22:
                word = (word & ~(65535 << shift)) | ((rng.randint(-6, 6) + 32768) << shift)
        if rng.random() < 0.2:
            word ^= 1 << rng.randint(48, 49)
        code = [word, rng.choice([0, 1, 2, P - 1, P - 2, vm.MAX_WORD, rng.randrange(P)])]
        stack = tuple(rng.choice(seeds + [rng.randrange(P)]) for _ in range(6))
        yield Case(f"general {i}", code, stack, 1, 7, rng.randint(1, 6), rng.randint(1, 6))

    # Stop at different steps and capacities inside or between append batches.
    for i in range(400):
        code = []
        for _ in range(3):
            op = rng.choice(([ADD], [MUL], [0x482480017FFF8000, rng.randrange(P)],
                             [0x484480017FFF8000, rng.randrange(P)]))
            code += op * rng.randrange(1, 10)
        stack = tuple(rng.choice(seeds + [rng.randrange(P)]) for _ in range(2))
        yield Case(f"batches {i}", code, stack, rng.randrange(1, 18), rng.randint(2, 20))


def oracle(case):
    n = len(case.code)
    words = (vm.Felt * n)(*(vm.Felt.parse(str(x)) for x in case.code))
    program = vm.program(words, n)
    machine = vm.new(program, (vm.Word * 2)(n, case.cap), 2, 0)
    try:
        if not machine:
            raise MemoryError(case.name)
        vm.require_v4(machine, 1)
        vm.load([[None if x is None else {"ptr": x} if isinstance(x, tuple) else {"felt": str(x)}
                  for x in case.stack]], machine)
        vm.start(machine, vm.Regs(vm.Addr(), case.ap, case.fp))
        done = vm.Word()
        rc = vm.execute(machine, case.steps, None, None, done, 0)
        cells = []
        for i in range(vm.size(machine, 1)):
            cell = vm.read(machine, vm.Addr(1, i))
            cells.append(None if not cell.kind else int(cell.v.f) if cell.kind == 1
                         else (cell.v.p.seg, cell.v.p.off))
        return [rc, done.value, *vm.regs(machine).row()], cells
    finally:
        vm.free(machine)
        vm.release(program)


def encode(x):
    if x is None:
        return "_"
    return f"{x[0]}:{x[1]}" if isinstance(x, tuple) else hex(x)


def decode(s):
    if s == "_":
        return None
    return tuple(map(int, s.split(":"))) if ":" in s else int(s, 16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stress", action="store_true", help="also test 2,000 generated cases")
    stress = parser.parse_args().stress
    counts = Counter()
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / "test.words"
        for case in cases(stress):
            expected = oracle(case)
            counts[vm.error(expected[0][0]).decode()] += 1
            path.write_text("".join(f"{word:#x}\n" for word in case.code))
            for mode in ("ref", "fast"):
                args = [ROOT / "build/blood-vm", "run", path, str(case.steps), str(case.cap),
                        str(case.ap), str(case.fp), mode, *map(encode, case.stack)]
                header, *cells = subprocess.check_output(args, text=True, timeout=10).splitlines()
                got = list(map(int, header.split())), list(map(decode, cells))
                if got != expected:
                    raise AssertionError(f"{mode} {case!r}\nC: {expected}\nBlood: {got}")
    print(f"{sum(counts.values())} cases matched cvm_run in both modes: {dict(counts)}")


if __name__ == "__main__":
    main()
