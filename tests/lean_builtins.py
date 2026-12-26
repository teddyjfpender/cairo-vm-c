"""Compare live Lean deduction, final checks and rounded stops with the C ABI."""
import argparse
import ctypes as c
import json
from pathlib import Path
import random
import subprocess
import tempfile

import lean
from lean import vm


class Signature(c.Structure):
    _fields_ = [("r", vm.Felt), ("s", vm.Felt)]


attach = vm.bind("bind", c.c_int, vm.Ptr, c.c_long, c.c_int)
register = vm.bind("signatures", c.c_int, vm.Ptr, c.c_long, c.POINTER(Signature), vm.Word)
deduce = vm.bind("deduce", c.c_int, vm.Ptr, vm.Addr, c.POINTER(vm.Value))
validate = vm.bind("validate_final", c.c_int, vm.Ptr, c.c_long, vm.Word, c.POINTER(vm.Addr))
table_new = vm.bind("pedersen_table_new", vm.Ptr)
table_free = vm.bind("pedersen_table_free", None, vm.Ptr)
use_table = vm.bind("use_table", None, vm.Ptr, vm.Ptr)
cache_new = vm.bind("cache_new", vm.Ptr, vm.Word)
cache_free = vm.bind("cache_free", None, vm.Ptr)
use_cache = vm.bind("use_cache", None, vm.Ptr, vm.Ptr)
KINDS = ["none", "output", "range_check", "range_check96", "bitwise", "pedersen",
         "poseidon", "ec_op", "keccak", "segment_arena", "ecdsa", "add_mod", "mul_mod"]
CAPACITY = 32


def cell(x):
    if x is None:
        return None
    if isinstance(x, tuple):
        return {"ptr": list(x)}
    return {"felt": str(x)}


def cases():
    # Two identical stores, the second claiming an oversized final output.
    # Storage reserve is independent of the finalized allocation in both runs.
    for final_size in (3, CAPACITY):
        yield "output", [[1, None, (1, 0)]], [0], [], final_size
    for name, bits in [("range_check", 128), ("range_check96", 96)]:
        for values in [[0, 2**bits-1], [2**bits], [(1, 0)], [0, None, 7]]:
            yield name, [values], [], []

    for row in [[13, 7], [13, 7, 5, 10, 15], [13, 7, 5, 11, 15],
                [13, None, 5], [2**251-1, 1], [2**251, 1], [(1, 0), 1]]:
        yield "bitwise", [row], list(range(5)), []
    for row in [[1, 2, 3], [0, vm.P-1, 2**192], [1, 2, 3, 0], [1, 2], [1, 2, (1, 0)]]:
        yield "poseidon", [row], [3, 4, 5], []
    for row in [[0, 0], [1, 2], [1, 2, 0], [None, 1], [(1, 0), 1]]:
        yield "pedersen", [row], [2], []
    # Force a full carry through the low 248 bits, adjacent high-digit
    # changes on a shared prefix, and a new prefix at the field boundary.
    split = 1 << 248
    left = 4*split - 1
    yield "pedersen", [[left, split-1, None, left, 8*split, None,
                        left, 2*split-1, None, vm.P-1, left]], [2, 5, 8, 11], []
    for row in [[0]*8, list(range(8)), [2**200] + [0]*7, [0]*7, [0]*8 + [0]]:
        yield "keccak", [row], list(range(8, 16)), []

    # The first bad operand wins. A pointer is an error even if a later
    # cell is unavailable. A hole before that pointer precludes deduction.
    for name, output in [("poseidon", 3), ("ec_op", 5), ("keccak", 8)]:
        for row in [[(1, 0)], [None, (1, 0)]]:
            yield name, [row], [output], []
    # Keccak also checks the width of each individual word before reading
    # the next one. Exercise both a short row and an interior hole.
    for row in [[2**200], [2**200, None] + [0]*6, [None, 2**200]]:
        yield "keccak", [row], [8], []

    # The same pinned positive vectors as Builtins/EcOp.lean and Ecdsa.lean.
    generator = [
        0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca,
        0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f]
    preset = [
        0x68caa9509b7c2e90b4d92661cbf7c465471c1e8598c5f989691eef6653e0f38,
        0x79a8673f498531002fc549e06ff2010ffc0c191cceb7da5532acb95cdcb591]
    for row in [preset + generator + [34], generator*2 + [1], [0]*5]:
        yield "ec_op", [row], [5, 6], []
    signature = [
        0x411494b501a98abd8262b0da1351e17899a0c4ef23dd2f96fec5ba847310b20,
        0x405c3191ab3883ef2b763af35bc5f5d15b3b4e99461d70e84c654a351a7c81b]
    for msg, sig in [(2, signature), (3, signature), (2**251, signature), (2, [])]:
        yield "ecdsa", [[generator[0], msg]], [], sig
    for suffix in [[], [9], [9, None, 3], [9, None, 3, 4]]:
        yield "segment_arena", [[], [(2, 0), 0, 0] + suffix], [], []
    for name, result in [("add_mod", 5), ("mul_mod", 6)]:
        header = [7, 0, 0, 0, (3, 0), (4, 0), 1]
        for z in (result, result+1):
            values = [2, 0, 0, 0, 3, 0, 0, 0, z, 0, 0, 0]
            yield name, [header, values, [0, 4, 8]], [], []


def grid():
    """Reproducible sparse segments, short rows, wrong tags and stop bounds."""
    rng = random.Random(218)
    choices = [0, 1, (1, 0), None, 2**200, 2**128, 2**251, 2**96, (3, 5), vm.P - 1]
    # Name, row width and number of input columns.
    shapes = [("pedersen", 3, 2), ("bitwise", 5, 2), ("ec_op", 7, 5), ("poseidon", 6, 3),
              ("keccak", 16, 8), ("ecdsa", 2, 2), ("output", 1, 1), ("range_check", 1, 1),
              ("range_check96", 1, 1), ("segment_arena", 3, 3)]
    for name, width, inputs in shapes:
        for _ in range(90):
            size = rng.randrange(1, max(2, 2*width - 2))
            row = [rng.choice(choices) for _ in range(size)]
            # Neither runtime counts unassigned trailing storage as used.
            while row and row[-1] is None:
                row.pop()
            data = [[], [(2, 0), 0, 0] + row] if name == "segment_arena" else [row]
            used = len(data[-1])
            capacity = rng.choice([used, 0, used+1, rng.randrange(CAPACITY+1), CAPACITY])
            yield name, data, [inputs] if inputs < width else [], [], capacity

    # One to three gates share the modulus and value table. Check both
    # complete chains and mutations to headers, offsets and operand words.
    for name, result in [("add_mod", 5), ("mul_mod", 6)]:
        for i in range(90):
            count = rng.randrange(1, 4)
            values = [2, 0, 0, 0, 3, 0, 0, 0, result, 0, 0, 0]
            offsets = [0, 4, 8] * count
            headers = []
            for j in range(count):
                headers.extend([7, 0, 0, 0, (3, 0), (4, j*3), count-j])
            if i % 3:
                row = rng.choice([headers, values, offsets])
                row[rng.randrange(len(row))] = rng.choice(
                    [1, 0, (3, 4), (0, 0), 2**96, 2**64, 2**251, (3, 2**64-1), None])
                if row[-1] is None:
                    row.pop()
            if i % 7 == 2:
                headers.pop()
            while headers and headers[-1] is None:
                headers.pop()
            capacity = rng.choice([CAPACITY, len(headers), len(headers)+1,
                                   rng.randrange(CAPACITY+1)])
            yield name, [headers, values, offsets], [], [], capacity


def request(name, data, columns, signature, final_size=CAPACITY):
    scenario = dict(program=["0"], data=[[]] + [list(map(cell, row)) for row in data],
                    ap=0, fp=0, steps=0, extensions=[False]*3)
    segment = 3 if name == "segment_arena" else 2
    return dict(lean.request(scenario), name=name, used=len(data[segment-2]),
                columns=columns, capacity=final_size, signature=list(map(str, signature)))


def checked(rc):
    if rc:
        raise AssertionError(vm.error(rc).decode())


def evaluate(program, name, data, columns, signature, final_size=CAPACITY, *, table=None):
    segment = 3 if name == "segment_arena" else 2
    caps = (vm.Word * 5)(1, 1, CAPACITY, CAPACITY, CAPACITY)
    handle = vm.new(program, caps, len(caps), 0)
    if not handle:
        raise MemoryError("builtin VM")
    cache = None
    try:
        if table:
            # A single slot forces a cache miss on every distinct pair.
            cache = cache_new(1)
            if not cache:
                raise MemoryError("Pedersen cache")
            use_table(handle, table)
            use_cache(handle, cache)
        checked(attach(handle, segment, KINDS.index(name)))
        if signature:
            sig = Signature(*(vm.Felt.parse(str(i)) for i in signature))
            checked(register(handle, segment, c.byref(sig), 1))
        for index, row in enumerate(data, start=2):
            for off, item in enumerate(row):
                if item is not None:
                    rc = vm.write(handle, vm.Addr(index, off), vm.Value.parse(cell(item)))
                    # C enforces the range bound on insertion. Lean checks the
                    # same condition as part of final instance validation.
                    if name in ("range_check", "range_check96") and vm.error(rc) == b"invalid_builtin":
                        return [False, None, []]
                    checked(rc)
        values = []
        for i in columns:
            output = vm.Value()
            rc = deduce(handle, vm.Addr(segment, i), c.byref(output))
            if rc:
                label = vm.error(rc).decode()
                values.append(None if label == "missing_cell" else label)
            else:
                values.append(output.export()["felt"])
        stop = vm.Addr()
        rc = validate(handle, segment, final_size, c.byref(stop))
        if rc and vm.error(rc) not in (b"missing_cell", b"invalid_builtin"):
            checked(rc)
        return [not rc, None if rc else [stop.seg, stop.off], values]
    finally:
        vm.free(handle)
        cache_free(cache)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean-bin", help="invoke lean directly with an already built LEAN_PATH")
    args = parser.parse_args()
    batch = [*cases(), *grid()]
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "builtins.jsonl"
        with path.open("w") as f:
            for case in batch:
                print(json.dumps(request(*case)), file=f)
        script = lean.BASE / "tools/lean_builtins.lean"
        result = subprocess.run(command + ["--run", script, path], cwd=lean.ROOT,
                                stdout=subprocess.PIPE, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout[-2000:])
    program = vm.program((vm.Felt * 1)(), 1)
    if not program:
        raise MemoryError("builtin program")
    mismatches = []
    table = table_new()
    try:
        if not table:
            raise MemoryError("Pedersen table")
        for case, line in zip(batch, result.stdout.splitlines(), strict=True):
            actual = evaluate(program, *case)
            expected = json.loads(line)
            if actual != expected:
                mismatches.append(f"{case}: C {actual}, Lean {expected}")
            if case[0] == "pedersen":
                fast = evaluate(program, *case, table=table)
                if fast != expected:
                    mismatches.append(f"{case}: C table {fast}, Lean {expected}")
    finally:
        table_free(table)
        vm.release(program)
    if mismatches:
        raise AssertionError("\n".join(mismatches))
    print(f"Lean builtin differential passed {len(batch)} cases over {len(set(x[0] for x in batch))} types")


if __name__ == "__main__":
    main()
