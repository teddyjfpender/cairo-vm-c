"""Check the public runner, terminal conditions and relocation against live Lean."""
import argparse
import ctypes as c
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import tempfile

import lean
import proof as proof_tests
from lean import instruction, vm
from lean_builtins import KINDS, checked

N = 11
LAYOUTS = ["plain", "small", "dex", "perpetual", "dex_with_bitwise", "recursive",
           "recursive_with_poseidon", "recursive_large_output", "starknet",
           "starknet_with_keccak", "all_solidity", "all_cairo", "all_cairo_stwo",
           "stwo_no_ecop"]
ORDER = ["output", "pedersen", "range_check", "ecdsa", "bitwise", "ec_op",
         "keccak", "poseidon", "range_check96", "add_mod", "mul_mod"]
RET = 0x208b7fff7fff7ffe


class Config(c.Structure):
    _fields_ = [("layout", c.c_char_p), ("declared", c.POINTER(c.c_int)), ("count", vm.Word),
                ("proof", c.c_int), ("modular", c.c_int), ("allow", c.c_int),
                ("entry", vm.Word), ("finish", vm.Word)]


class Plan(c.Structure):
    _fields_ = [("initial", vm.Regs), ("target", vm.Addr), ("count", vm.Word),
                ("active", vm.Word), ("zero", vm.Word), ("segments", vm.Word),
                ("proof", c.c_int), ("kinds", c.c_int*N), ("bindings", vm.Word*N)]


class Span(c.Structure):
    _fields_ = [("base", vm.Word), ("width", vm.Word)]


class Absolute(c.Structure):
    _fields_ = [("pc", vm.Word), ("ap", vm.Word), ("fp", vm.Word)]


Sink = c.CFUNCTYPE(c.c_int, vm.Ptr, vm.Word, c.POINTER(vm.Felt))
prepare = vm.bind("prepare_runner", c.c_int, c.POINTER(Plan), c.POINTER(Config))
initialize = vm.bind("initialize", c.c_int, vm.Ptr, c.POINTER(Plan))
finish = vm.bind("finish", c.c_int, vm.Ptr, c.POINTER(Plan), c.POINTER(vm.Word))
ranges = vm.bind("ranges", c.c_int, vm.Ptr, c.POINTER(vm.Word), c.POINTER(Span), vm.Word)
pointer = vm.bind("relocate_pointer", c.c_int, c.POINTER(Span), vm.Word, vm.Addr, c.POINTER(vm.Word))
cell = vm.bind("relocate_cell", c.c_int, c.POINTER(Span), vm.Word, vm.Addr, c.POINTER(vm.Word))
registers = vm.bind("relocate_regs", c.c_int, c.POINTER(Span), vm.Word, vm.Regs, c.POINTER(Absolute))
relocate = vm.bind("relocate_memory", c.c_int, vm.Ptr, c.POINTER(Span), vm.Word, Sink, vm.Ptr)


def scenario(layout, names, proof=False, modular=False, allow=False):
    # Execution returns each unadvanced builtin pointer before RET. The canonical
    # proof frame has them in place and only needs to advance AP to its end.
    n = len(names)
    if proof:
        words = [0, instruction(0x407, -1, -1, 1), n]
    else:
        words = [0] + [instruction(0x480a, 0, -1, i-n-2) for i in range(n)] + [RET]
    return dict(layout=layout, names=names, proof=proof, modular=modular, allow=allow,
                entry=1, finish=len(words), words=list(map(str, words)), fuel=32)


def nested_calls():
    """Follow CALL/RET links through fresh frames to the original builtin base."""
    for depth in [1, 2, 4]:
        # Each caller does CALL rel 3 followed by its own RET.
        callers = [0] + [0x1104800180018000, 3, RET] * depth
        base = -(3 + 2*depth)
        for x, stop, cut in [(13, 5, 0), (13, 5, 1), (13, 4, 0), (2**251, 5, 0)]:
            words = callers.copy()
            for i, value in enumerate([x, 7]):
                # Push a value and assert it equals [[fp+base]+i].
                words.extend([instruction(0x4806), value, instruction(0x4002, -1, base, i)])
            # Read all three deduced outputs and return the stop pointer.
            words.extend(instruction(0x4802, 0, base, i) for i in [2, 3, 4])
            words.extend([instruction(0x4826, 0, base, 1), stop, RET])
            q = dict(scenario("recursive", ["bitwise"]), words=list(map(str, words)),
                     finish=len(words), fuel=9 + 2*depth - cut)
            yield q, "accepted" if x == 13 and stop == 5 and not cut else "failed run"


def cases():
    for layout in LAYOUTS:
        for proof in [False, True]:
            yield scenario(layout, [], proof), "accepted"
            for modular in [False, True]:
                yield scenario(layout, ORDER, proof, modular, True), "accepted"
    for layout, names in [("dynamic", []), ("plain", ["output"]), ("small", ["segment_arena"]),
                          ("small", ["output"]*2), ("small", ["range_check", "output"]),
                          ("all_cairo", ["mul_mod"])]:
        yield scenario(layout, names), "invalid plan"
    yield dict(scenario("plain", []), fuel=0), "failed run"
    yield dict(scenario("plain", []), entry=99), "failed run"
    yield from nested_calls()
    for _, doc, layout, used, *_ in proof_tests.fixtures():
        entry = doc["identifiers"]["__main__.__start__"]["pc"]
        stop = doc["identifiers"]["__main__.__end__"]["pc"]
        words = [str(int(x, 16)) for x in doc["data"]]
        for fuel in (used-1, used):
            yield dict(scenario(layout, doc["builtins"], proof=True), entry=entry, finish=stop,
                       fuel=fuel, words=words), "accepted" if fuel == used else "failed run"
    # A compiled CairoZero program reads derived Pedersen and bitwise
    # cells from the runner's static builtin segments. The CPU needs all
    # 79 instructions, with no external hint or supplied witness.
    fixture = json.loads((lean.BASE / "bench/permissions.json").read_text())
    if fixture["hints"] or fixture["builtins"] != ["output", "pedersen", "range_check", "bitwise"]:
        raise ValueError("expected the hint-free compiled permissions fixture")
    words = [str(int(x, 16)) for x in fixture["data"]]
    entry = fixture["identifiers"]["__main__.main"]["pc"]
    for fuel in (78, 79):
        yield dict(scenario("starknet", fixture["builtins"]), entry=entry, words=words,
                   finish=len(words), fuel=fuel), "accepted" if fuel == 79 else "failed run"
    for count in [0, 1]:
        # Materialize a real output word via double dereference. An unchanged
        # return pointer must now fail the rounded stop check.
        words = [0, instruction(0x4806), 5, instruction(0x4002, -1, -3, 0),
                 instruction(0x4826, 0, -3, 1), count, RET]
        yield dict(scenario("small", ["output"]), words=list(map(str, words))), (
            "accepted" if count else "failed run")


def memory(v, n):
    return [[vm.read(v, vm.Addr(s, i)).export() for i in range(vm.size(v, s))]
            for s in range(n)]


def summary(v, q):
    rows = []
    for s, values in enumerate(memory(v, q.segments)):
        for i, value in enumerate(values):
            if value is not None:
                rows.append([[s, i], value.get("felt", value.get("ptr"))])
    r = vm.regs(v)
    return [[q.target.seg, q.target.off], q.segments, q.zero,
            [KINDS[i] for i in q.kinds[:q.active]], q.bindings[:q.count],
            [r.pc.seg, r.pc.off], r.ap, r.fp, rows]


def relocation(v, n, widths):
    spans = (Span*n)()
    sizes = None if widths is None else (vm.Word*n)(*widths)
    if ranges(v, sizes, spans, n):
        return None
    absolute = Absolute()
    checked(registers(spans, n, vm.regs(v), c.byref(absolute)))
    entries = []

    @Sink
    def emit(_, key, value):
        entries.append([key, str(int(value.contents))])
        return 0

    checked(relocate(v, spans, n, emit, None))
    probes = []
    for i, span in enumerate(spans):
        end = vm.Addr(i, span.width)
        key = vm.Word()
        probes.append([None if fn(spans, n, end, c.byref(key)) else key.value
                       for fn in (pointer, cell)])
    return [[[x.base, x.width] for x in spans], [absolute.pc, absolute.ap, absolute.fp],
            entries, probes]


def terminal(v, q):
    base = vm.Word()
    return None if finish(v, c.byref(q), c.byref(base)) else base.value


def probes(v, q, image_size):
    n = q.segments
    sizes = [vm.size(v, i) for i in range(n)]
    reports = [relocation(v, n, s) for s in
               (None, [x+1 for x in sizes], [vm.MAX_WORD] + sizes[1:])]
    changes = []
    start = vm.regs(v)
    for reg in ["pc", "fp", "ap"]:
        r = vm.regs(v)
        if reg == "pc":
            r.pc.off += 1
        else:
            setattr(r, reg, getattr(r, reg)+1)
        vm.start(v, r)
        changes.append(terminal(v, q))
        vm.start(v, start)
    checked(vm.write(v, vm.Addr(0, image_size), vm.Value.parse({"felt": "0"})))
    changes.append(terminal(v, q))
    return [changes, *reports]


def execute(case):
    kinds = (c.c_int * len(case["names"]))(*(KINDS.index(n) for n in case["names"]))
    cfg = Config(case["layout"].encode(), kinds, len(kinds), case["proof"], case["modular"],
                 case["allow"], case["entry"], case["finish"])
    q = Plan()
    if prepare(c.byref(q), c.byref(cfg)):
        return case, None, "invalid plan"
    length = len(case["words"])
    words = (vm.Felt*length)(*(vm.Felt.parse(x) for x in case["words"]))
    program = vm.program(words, length)
    if not program:
        raise MemoryError("runner program")
    v = None
    try:
        caps = (vm.Word*q.segments)(length+1, 512, *([64]*(q.segments-2)))
        v = vm.new(program, caps, q.segments, 0)
        if not v:
            raise MemoryError("runner")
        checked(initialize(v, c.byref(q)))
        initial = summary(v, q)
        done = vm.Word()
        rc = vm.execute(v, case["fuel"], c.byref(q.target), None, c.byref(done), 1)
        base = None if rc else terminal(v, q)
        if base is None:
            return case, [initial, None], "failed run"
        spec = dict(program=case["words"], extensions=[False]*3)
        claim = lean.trace(spec, [vm.regs(v).row()], memory(v, q.segments)) + [["executed"]]
        request = dict(case, claim=claim, base=base)
        return request, [initial, [True, probes(v, q, length)]], "accepted"
    finally:
        vm.free(v)
        vm.release(program)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean-bin", help="invoke lean directly with an already built LEAN_PATH")
    args = parser.parse_args()
    batch = []
    for case, wanted in cases():
        request, observable, outcome = execute(case)
        if wanted != outcome:
            raise AssertionError(f"{case}: expected {wanted}, got {outcome}")
        batch.append((request, observable))
        if case["names"] == ["bitwise"] and outcome == "accepted":
            row = [v for (seg, _), v in request["claim"][4] if seg == "2"]
            if row != [["felt", str(x)] for x in [13, 7, 5, 10, 15]]:
                raise AssertionError("nested bitwise output")
        if case["fuel"] == 79:
            # Keep every public input and terminal register. Corrupt a single
            # derived Pedersen cell in the observed memory claim.
            forged, rejected = deepcopy((request, observable))
            binding, = [cell for cell in forged["claim"][4] if cell[0] == ["3", "2"]]
            binding[1] = ["felt", "1" if binding[1] == ["felt", "0"] else "0"]
            rejected[1][0] = False
            batch.append((forged, rejected))
    # Tamper independently with every component covered by accepted_execution.
    for name in ["base", "register", "cell", "verdict", "history", "profile", "image"]:
        request, observable = deepcopy(batch[0])
        if name == "base":
            request["base"] += 1
        elif name == "register":
            request["claim"][3][0][1] = "99"
        elif name == "cell":
            request["claim"][4][-1][1] = ["felt", "99"]
        elif name == "verdict":
            request["claim"][-1] = ["rejected", "runner", "wrong_status"]
        elif name == "history":
            request["claim"][3].insert(0, [["0", "0"], "0", "0"])
        elif name == "profile":
            request["claim"][1][2] = [True, False, False]
        else:
            request["claim"][2][1] = []
        observable[1][0] = False
        batch.append((request, observable))
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "runner.jsonl"
        with path.open("w") as f:
            for request, _ in batch:
                print(json.dumps(request), file=f)
        script = lean.BASE / "tools/lean_runner.lean"
        result = subprocess.run(command + ["--run", script, path], cwd=lean.ROOT,
                                stdout=subprocess.PIPE, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout[-2000:])
    for (request, observed), line in zip(batch, result.stdout.splitlines(), strict=True):
        expected = json.loads(line)
        if observed != expected:
            raise AssertionError(f"{request}: C {observed}, Lean {expected}")
    print(f"Lean runner and relocation passed {len(batch)} cases over {len(LAYOUTS)} layouts")


if __name__ == "__main__":
    main()
