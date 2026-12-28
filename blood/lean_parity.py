"""Compare both Blood engines directly with the executable Cairo VM Lean model."""
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

from parity import ADD, COPY, MUL, P, PUSH, ROOT, decode, encode, vm

sys.path.insert(0, str(ROOT / "tests"))
import lean


def scenarios():
    yield from lean.recurrence()
    rng = random.Random(741)
    # Exercise groups, their tails, and errors after a committed prefix.
    for kind in ("fib", "mixed", "products"):
        code = []
        for _ in range(129):
            op = ADD if kind == "fib" else MUL if kind == "products" else rng.choice(
                [ADD, MUL, COPY, PUSH, 0x482480017FFF8000])
            code.append(op)
            if op in (PUSH, 0x482480017FFF8000):
                code.append(rng.randrange(P))
        for n in (0, 1, 2, 7, 8, 31, 32, 63, 64, 65, 127, 128, 129, 130):
            yield f"{kind}/{n}", dict(
                program=list(map(str, [*code, 1 << 128])),
                data=[[{"felt": str(P - 3)}, {"felt": "7"}]],
                steps=n, ap=2, fp=2, extensions=[False] * 3), None


def check(path, name, case, expected, mode):
    image, = case["data"]
    stack = [int(v["felt"]) if "felt" in v else tuple(v["ptr"]) for v in image]
    words = case["program"]
    path.write_text("".join(f"{int(w):#x}\n" for w in words))
    binary = ROOT / "build/blood-vm"
    args = [str(len(image) + 2 * case["steps"] + 1), str(case["ap"]), str(case["fp"]),
            mode, *map(encode, stack)]
    run = [binary, "run", path, str(case["steps"]), *args]
    header, *cells = subprocess.check_output(run, text=True, timeout=15).splitlines()
    rc, done, seg, pc, ap, fp = map(int, header.split())
    rows = expected[3]
    error = vm.error(rc).decode() if rc else None
    if (error, done, [[str(seg), str(pc)], str(ap), str(fp)]) != (
            lean.expected_error(expected[-1]), len(rows) - 1, rows[-1]):
        raise AssertionError((name, mode, header, error, rows[-1], expected[-1]))
    bindings = []
    for offset, cell in enumerate(map(decode, cells)):
        if cell is not None:
            value = ["felt", str(cell)] if isinstance(cell, int) else ["ptr", list(map(str, cell))]
            bindings.append([["1", str(offset)], value])
    if bindings != [pair for pair in expected[4] if pair[0][0] == "1"]:
        raise AssertionError((name, mode, "stack bindings"))
    # Trace mode emits only successful runs. Replay exactly the committed prefix.
    trace = subprocess.check_output([binary, "trace", path, str(done), *args], timeout=15)
    base = 1 + len(words)
    wanted = bytearray()
    for (segment, offset), ap, fp in rows[:-1]:
        if segment != "0":
            raise ValueError("unexpected program segment")
        wanted.extend(struct.pack("<QQQ", base + int(ap), base + int(fp), 1 + int(offset)))
    if trace != wanted:
        raise AssertionError((name, mode, "relocated trace"))


def main():
    cases = list(scenarios())
    results = lean.oracle(cases, None)
    with tempfile.TemporaryDirectory() as directory:
        for (name, case, _), expected in zip(cases, results, strict=True):
            for mode in ("ref", "fast"):
                check(Path(directory) / "code.words", name, case, expected, mode)
    print(f"Both Blood modes matched Lean on {len(cases)} CPU prefixes "
          f"and {sum(len(x[3]) - 1 for x in results)} committed steps each")


if __name__ == "__main__":
    main()
