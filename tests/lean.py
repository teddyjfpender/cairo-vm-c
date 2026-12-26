"""Compare both C interpreters to live Lean execution and pinned Rust snapshots.

Build the pinned modules first, in the checkout named by CAIRO_VM_LEAN:
    lake build CairoVM.Execution.Dispatch CairoVM.Trace.Types
Then run tests/lean.py here.
Use --fixtures for the Rust corpus alone on systems without Lean.
"""
import argparse
from collections import Counter
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile

BASE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(BASE / "tools"), str(BASE / "tests")]
from lean_home import LEAN as ROOT, home
import vm

# Translation of the host64 CPU error vocabulary. Unknown diagnostics fail closed.
LEAN_ERRORS = {
    "invalidInstruction": "invalid_instruction",
    "unsupportedExtension": "unsupported_extension",
    "missingCell": "missing_cell",
    "conflictingWrite": "conflicting_write",
    "invalidAddress": "invalid_address",
    "invalidOperand": "invalid_operand",
    "arithmeticError": "arithmetic",
    "assertionFailed": "assertion_failed",
}
RUST_ERRORS = {
    "InvalidOp1Reg": "invalid_instruction",
    "InvalidOpcodeExtension": "invalid_instruction",
    "InvalidInstructionEncoding": "invalid_instruction",
    "DiffAssertValues": "assertion_failed",
    "Memory.InconsistentMemory": "conflicting_write",
    "Math.QM31UnreducedError": "invalid_operand",
}


def corpus():
    directory = ROOT / "fixtures/reference"
    manifest = json.loads((directory / "manifest.json").read_text())
    if manifest["vm_version"] != "3.2.0" or not manifest["cases"]:
        raise ValueError("missing pinned historical Rust corpus")
    for case in manifest["cases"]:
        def load(key):
            path = directory / case[key]
            content = path.read_bytes()
            if hashlib.sha256(content).hexdigest() != case[key + "_sha256"]:
                raise ValueError(f"fixture hash mismatch in {path}")
            return json.loads(content)
        yield case["input"], load("input"), load("trace")


def bindings(memory):
    for segment, cells in enumerate(memory):
        for offset, value in enumerate(cells):
            if value is not None:
                if "felt" in value:
                    tagged = ["felt", str(value["felt"])]
                else:
                    tagged = ["ptr", list(map(str, value["ptr"]))]
                yield [[str(segment), str(offset)], tagged]


def project(memory, coords):
    table = {tuple(address): value for address, value in memory}
    return [[key, table[tuple(key)]] for key in (list(map(str, a)) for a in sorted(coords))]


def trace(scenario, registers, memory, initial=False):
    rows = [[[str(s), str(o)], str(ap), str(fp)] for s, o, ap, fp in registers]
    cells = list(bindings(memory))
    return ["cairo-vm-trace-v1", ["plain", [], scenario["extensions"]],
            [["0", "0"], scenario["program"]], rows, cells,
            project(cells, scenario.get("public_input", [])),
            [] if initial else project(cells, scenario.get("public_output", []))]


def request(scenario):
    start = [[0, scenario.get("pc", 0), scenario["ap"], scenario["fp"]]]
    image = [{"felt": w} for w in scenario["program"]]
    if "cost_ptr" in scenario:
        image.append({"ptr": scenario["cost_ptr"]})
    mem = [image] + scenario["data"]
    initial = trace(scenario, start, mem, initial=True) + [["executed"]]
    return {"initial": initial, "steps": scenario["steps"],
            "outputs": scenario.get("public_output", [])}


def oracle(cases, lean_bin):
    command = [lean_bin] if lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        batch = Path(tmp) / "scenarios.jsonl"
        with batch.open("w") as f:
            for _, scenario, _ in cases:
                print(json.dumps(request(scenario)), file=f)
        program = BASE / "tools/lean_oracle.lean"
        proc = subprocess.run(command + ["--run", program, batch], cwd=home(), text=True,
                              stdout=subprocess.PIPE, check=False)
        if proc.returncode:
            sys.stderr.write(proc.stdout[-2000:])
            proc.check_returncode()
    results = [json.loads(line) for line in proc.stdout.splitlines()]
    if len(results) != len(cases):
        raise ValueError("Lean oracle returned a partial batch")
    return results


def expected_error(outcome):
    if outcome == ["executed"]:
        return None
    status, stage, name = outcome
    if name.startswith("CairoVM.StepError."):
        kind = LEAN_ERRORS[name.split()[0].split(".")[-1]]
    else:
        kind = RUST_ERRORS[name]
    if status != "rejected" or stage != ("decode" if kind == "invalid_instruction" else "step"):
        raise ValueError(f"unrecognized outcome {outcome}")
    return kind


def compare(name, scenario, expected, fast):
    observed = vm.run(scenario, fast=fast)
    actual = trace(scenario, observed["registers"], observed["memory"]) + [observed["error"]]
    wanted = expected[:-1] + [expected_error(expected[-1])]
    fields = ["schema", "profile", "program", "registers", "memory", "input", "output", "error"]
    for label, got, want in zip(fields, actual, wanted, strict=True):
        if got != want:
            if label in ("registers", "memory", "input", "output"):
                index = next((j for j, (x, y) in enumerate(zip(got, want)) if x != y),
                             min(len(got), len(want)))
                label += f"[{index}]"
                got, want = got[index:index+1], want[index:index+1]
            raise AssertionError(f"{name}, fast={fast}: {label} {got!r}, expected {want!r}")
    if observed["done"] != len(expected[3]) - 1:
        raise AssertionError(f"{name}, fast={fast}: incorrect number of committed steps")
    if fast:
        # Running without a trace allows C to group several instructions.
        # Compare its final registers, committed step count, error and every cell.
        grouped = vm.run(scenario, fast=True, trace_enabled=False)
        if grouped != dict(observed, registers=observed["registers"][-1:]):
            raise AssertionError(f"{name}: optimized untraced run disagrees with trace")
        if vm.run(scenario, fast=True, trace_enabled=False, hinted=True) != grouped:
            raise AssertionError(f"{name}: live class dispatcher disagrees with grouped run")
        if hasattr(vm.lib, "cvm_observe_hinted"):
            if vm.run(scenario, fast=True, hinted=True) != observed:
                raise AssertionError(f"{name}: grouped register rows disagree with trace")


def instruction(flags, dst=0, op0=-1, op1=1):
    return (flags << 48) | ((op1 + 32768) << 32) | ((op0 + 32768) << 16) | (dst + 32768)


def recurrence():
    """Run the compiled recurrence benchmark to completion and at cut points."""
    image = (BASE / "bench/real.words").read_text().split()
    words = [str(int(x, 16)) for x in image]
    for n in [0, 1, 8, 31]:
        stack = [{"felt": str(i)} for i in (n, 2, 3)] + [
            {"ptr": [1, 0]}, {"ptr": [0, len(words)]}]
        for steps in [8*n + 2, 8*n + 4]:
            yield f"recur/{n}/{steps}", dict(
                program=words, data=[stack], steps=steps, ap=5, fp=5,
                extensions=[False]*3, public_input=[[1, 0]], public_output=[]), None


def hairy_cairo():
    """Exact HC images at 804f25e7be81934143bfda3439a732cf109b9023.

    Keys are directories below tests/verification, each source is program.casm.json.
    Build a fresh segmented stack, including two return pointers. No calculated
    result or inner call frame comes from the published witness.
    """
    cases = {
        "pair": ("e5766d85bf0c34d236812fadf6fa5f6e0501a256bd44a2bce1987018504f861b",
                 [([17, 23], 3, [40, 391]), ([23, 17], 3, [40, 391])]),
        "open/branch": ("c733fd7e06c0204670a9f83d721237dfc5d3f5b58c1719490e8e523df4e63a34",
                        [([0, 17, 23], 4, [40]), ([1, 17, 23], 5, [818])]),
        "open/forward": ("5bb995c6f76ecb922f487742d79a34d46fe358b9fbe058ad7d7fd6ea314ed090",
                         [([0, 17, 23], 4, [40]), ([1, 17, 23], 11, [818])]),
    }
    images = json.loads((BASE / "tests/lean_hc.json").read_text())
    for name, (pin, inputs) in cases.items():
        image = images[name]
        wire = json.dumps(image, sort_keys=True, separators=(",", ":")) + "\n"
        if hashlib.sha256(wire.encode()).hexdigest() != pin:
            raise ValueError(f"changed CASM image: {name}")
        for args, steps, results in inputs:
            stack = [{"felt": str(x)} for x in args] + [{"ptr": [2, 0]}, {"ptr": [3, 0]}]
            scenario = dict(program=image["bytecode"], data=[stack, [], []],
                            steps=steps, ap=len(stack), fp=len(stack), extensions=[False]*3,
                            public_input=[[1, i] for i in range(len(args))], public_output=[])
            # Check the contract result and RET sentinel even if both VMs agree.
            end = vm.run(scenario)
            values = end["memory"][1][-len(results):]
            if (end["error"] or end["registers"][-1][:2] != [3, 0] or
                    values != [{"felt": str(n)} for n in results]):
                raise AssertionError(f"unexpected HC result: {name}, {args}, {end}")
            yield f"hc/{name}/{args[0]}", scenario, None


def generated(count):
    """Seeded raw programs, with neither results nor successor states supplied."""
    rng = random.Random(218)
    prime = 2**251 + 17 * 2**192 + 1
    def felt(n):
        return {"felt": str(n)}

    def sample():
        return rng.choice([0, 1, 2**64, prime - 1, rng.randrange(prime)])

    def scenario(words, cells, steps=1, ap=1):
        return {"program": list(map(str, words)), "data": [cells], "ap": ap,
                "fp": 0, "steps": steps, "extensions": [False] * 3,
                "public_input": [], "public_output": []}

    def rows():
        # Distinguish a zero-step prefix, true and false JNZ, bad offsets, and
        # extension refusal from a malformed instruction or unavailable operand.
        yield scenario([0], [], steps=0, ap=0)
        for dst in [felt(0), felt(1), {"ptr": [1, 0]}]:
            yield scenario([instruction(0x204, dst=-1), 3], [dst])
        yield scenario([instruction(0x4804, op1=2), 3], [felt(0)])
        yield scenario([instruction(0x4804, op0=-2), 3], [felt(0)])
        yield scenario([instruction(0x4800, op1=0)], [{"ptr": [1, 0]}])
        yield scenario([instruction(0x4800, op1=0)], [felt(0)])
        yield scenario([instruction(0x4800, op1=0)], [])
        yield scenario([instruction(0x4824), 4], [{"ptr": [1, 3]}])
        yield scenario([instruction(0x4844), 4], [{"ptr": [1, 3]}])
        yield scenario([instruction(0x4804 | 3 << 15 | 0x20), 3], [felt(1)])
        # The v3 decoder admits ASSERT_EQ + JNZ. Its result is unconstrained,
        # so an absent op1 cannot be filled by copying dst.
        yield scenario([instruction(0x4210, 0, 1, 2)], [felt(5), felt(1)], ap=0)
        # An indirect ASSERT_EQ may assign a suffix of segment 0 after the
        # image. The seal on program words must still hold.
        yield scenario([instruction(0x4000, 0, 1, 2), 1], [felt(9), {"ptr": [0, 0]}], ap=0)
        for flags in [0x4824, 0x4844]:
            # Exercise repeated operations with an early budget cut, a complete
            # group, and a conflicting destination in the middle of a group.
            chain = [instruction(flags), prime - 2] * 32
            yield scenario(chain, [felt(3)], steps=13)
            yield scenario(chain, [felt(3)], steps=32)
            yield scenario(chain, [felt(3)] + [None]*16 + [felt(0)], steps=32)
        for iteration in range(count):
            # Chains include AP-dependent results, holes and wide modular values.
            n = rng.randrange(1, 16)
            program = []
            for _ in range(n):
                program.extend([instruction(rng.choice([0x4804, 0x4824, 0x4844])), sample()])
            yield scenario(program, [felt(sample())], steps=n)
            # Deduce either operand from the known destination. Division by zero
            # has no unique inverse and must fail without exposing writes.
            op = rng.choice([0x4030, 0x4050])
            cells = [felt(sample()), felt(sample()), felt(sample())]
            cells[rng.randrange(1, 3)] = None
            yield scenario([instruction(op, dst=0, op0=1, op1=2)], cells, ap=0)
            # Step 2 can reject after the first has committed.
            yield scenario([instruction(0x4804), sample(), rng.getrandbits(66)],
                           [felt(1)], steps=2)

            # QM31 field products, sums and inverse deduction over all four
            # coordinates. Occasionally inject an unreduced limb.
            packed = [felt(sum(rng.randrange(2**31 - 1) << (36*j) for j in range(4)))
                      for _ in range(3)]
            hole = iteration % 3
            if iteration % 5 == 4:
                packed[(hole + 1) % 3] = felt((2**31 - 1) << 108)
            packed[hole] = None
            q = scenario([instruction((3 << 15) | op, dst=0, op0=1, op1=2)],
                         packed, ap=0)
            q["extensions"][2] = True
            yield q
            # Exercise compression, failure after partial calculated outputs
            # and missing inputs. Keep the references outside the CPU.
            flags = ((1 + iteration % 2) << 15) | 0x10
            b = scenario([instruction(flags, dst=1, op0=2, op1=3)],
                         [{"ptr": [4, 0]}, felt(rng.getrandbits(32)),
                          {"ptr": [2, 0]}, {"ptr": [3, 0]}], ap=0)
            b["extensions"] = [True, True, False]
            b["data"].extend([[felt(rng.getrandbits(32)) for _ in range(n)]
                              for n in [8, 16, 0]])
            if iteration % 4 == 2:
                b["data"][3] = [None] * 7 + [felt(2**32)]
            if iteration % 4 == 3:
                b["data"][2][15] = None
            yield b

    for i, test in enumerate(rows()):
        yield f"seed218/{i}", test, None


def blake_limits():
    # Offset UINT64_MAX is valid but unassigned. Missing first input takes
    # precedence over the invalid address of a subsequent input. Outputs
    # require all eight writes to be valid before anything commits.
    image = next(s for name, s, _ in corpus() if name == "inputs/blake.json")
    for index in (0, 2, 3):
        case = deepcopy(image)
        case["data"][0][index]["ptr"][1] = vm.MAX_WORD
        case["public_output"] = []
        yield f"blake/limit/{index}", case, None
    # Block evaluation precedes AP++. Read all operands via FP, then fail
    # on the missing output pointer at AP before considering AP overflow.
    for extension in (1, 2):
        flags = (extension << 15) | 0x80b
        case = dict(image, ap=vm.MAX_WORD, fp=0, program=[str(instruction(flags, 1, 2, 3))],
                    public_output=[], extensions=[True, True, False])
        yield f"blake/ap/{extension}", case, None


def contracts(path):
    sys.path.insert(0, str(BASE / "bench/contracts"))
    import frames
    # The host reconstructs hint, syscall and builtin cells. Each CPU
    # independently computes its register history and program writes.
    workloads = [(f"contract/{name}", s, None) for name, s in frames.cases(path)]
    if not workloads:
        raise ValueError("empty contract workload")
    return workloads


def operand_prefixes():
    """Check the specialized inverse, indirect and branch paths at every cut."""
    def prefixes(name, code, data, steps, ap=0):
        for n in range(steps + 1):
            yield f"{name}/{n}", dict(program=list(map(str, code)), data=data, ap=ap,
                                     fp=3, extensions=[True]*3, steps=n), None

    # Solve a missing additive operand. Check the equation forward, then
    # branch on the displacement. A backwards delta must wrap in the field.
    eq = instruction(0x4030, 0, 1, 2)
    offsets = (0, 1, 2**63, vm.MAX_WORD)
    for slot in (1, 2):
        for x in offsets:
            for y in offsets:
                for seg in (1, 2):
                    cells = [{"ptr": [1, x]}, {"ptr": [seg, y]}]
                    cells.insert(slot, None)
                    code = [eq, eq, instruction(0x0206, slot), 3]
                    yield from prefixes(f"delta/{slot}/{seg}/{x}/{y}", code, [cells], 3)

    # Negative, positive, underflowing and overflowing offsets. A valid
    # write is followed by an identical check and a conflicting write.
    one, two = ({"felt": str(i)} for i in (1, 2))
    for offset, delta in ((0, 0), (0, -1), (1, -1), (32768, -32768),
                          (32767, -32768), (vm.MAX_WORD, 1)):
        write = instruction(0x4000, 0, 1, delta)
        code = [write, write, instruction(0x4000, 2, 1, delta)]
        cells = [one, {"ptr": [2, offset]}, two]
        yield from prefixes(f"indirect/{offset}/{delta}", code, [cells, []], 3)

    for n in (0, 1, 2**64, 2**128, 2**192, vm.P - 1):
        for inc in (0, 0x800):
            code = [instruction(0x0207 | inc, -3), 3]
            for ap in (0, 2**63, vm.MAX_WORD):
                yield from prefixes(f"jnz/{n}/{inc}/{ap}", code,
                                    [[{"felt": str(n)}, None, one]], 1, ap)


def indirect_prefixes():
    """AP advances, FP addressing, failures and entry inside an indirect run."""
    code = [
        instruction(0x4800, -5, -1, -1),
        instruction(0x4001, -4, -2, 0),
        instruction(0x4800, -4, -2, 1),
        instruction(0x4001, -2, -3, 2),
    ]
    values = [{"felt": str(n)} for n in (3, 7, 2**128, 13)]
    for start, ap in enumerate((5, 6, 6, 7)):
        for case in range(6):
            src, dst = list(values), values[:start]
            if case == 1:
                src[2] = None
            elif case == 2:
                src[1] = {"ptr": [1, 3]}
            elif case == 3:
                dst = values[:3]
            elif case == 4:
                dst = [None, values[3]]
            elif case == 5:
                dst = [None, None, values[0]]
            src.append({"ptr": [2, 1]})
            for n in range(5 - start):
                yield f"indirect-run/{start}/{case}/{n}", dict(
                    program=list(map(str, code)), data=[src, dst], pc=start,
                    ap=ap, fp=5, extensions=[True]*3, steps=n), None

    # Distinguish immutable code, the first suffix cell and an unset cell.
    for index in (0, 1, 2):
        for case, value in enumerate((None, values[0], {"ptr": [2, 0]})):
            yield f"program-load/{index}/{case}", dict(
                program=[str(instruction(0x4000, 0, 1, 0))],
                data=[[value, {"ptr": [0, index]}], []], cost_ptr=[2, 0],
                ap=0, fp=2, extensions=[True]*3, steps=1), None


def operand_aliases():
    """All four non-disjoint address partitions for copy, add and multiply."""
    numbers = (0, 1, vm.MAX_WORD, 2**64, 2**128-1, 2**128, 2**192, vm.P-1)
    values = [None] + [{"felt": str(n)} for n in numbers] + [
        {"ptr": [1, 0]}, {"ptr": [1, vm.MAX_WORD]}, {"ptr": [2, 1]}]
    for op in (0, 1, 2):
        for dst, a, b in ((0, 0, 1), (0, 1, 0), (0, 1, 1), (0, 0, 0)):
            # Keep the copy's dummy op0 at [fp-1], including when aliased.
            flags = 0x4010 | (op << 5) | (2 if not op else 0)
            code = instruction(flags, dst, a if op else -1, b)
            for i, x in enumerate(values):
                for j, y in enumerate(values if a or b else [None]):
                    yield f"alias/{op}/{a}/{b}/{i}/{j}", dict(
                        program=[str(code)], data=[[x, y], []], ap=0, fp=a+1,
                        extensions=[True]*3, steps=1), None

    # Both assignments use FP. AP overflow must reject even an otherwise
    # valid equation, and it must never leave a partially inferred value.
    for flags in (0x4827, 0x4847):
        code = instruction(flags, -2, -1)
        for ap in (2**63-1, 2**63, vm.MAX_WORD-1, vm.MAX_WORD):
            for i, x in enumerate(values):
                for imm in (0, 1, vm.P-1):
                    cells = [values[1], None] if x is None else [None, x]
                    yield f"high-ap/{flags}/{ap}/{i}/{imm}", dict(
                        program=[str(code), str(imm)], data=[cells, []], ap=ap,
                        fp=2, extensions=[True]*3, steps=1), None


def stress():
    """Enumerate inverse operand types and exercise unusual legal v3 flags."""
    zero, one, negative, high, wide = [{"felt": str(i)}
                                       for i in (0, 1, vm.P-1, vm.MAX_WORD, 2**64)]
    p, q, r = ({"ptr": [1, 0]}, {"ptr": [1, vm.MAX_WORD]}, {"ptr": [2, 0]})

    def scenario(ins, cells, ap, fp=2, immediate=1):
        return dict(program=[str(ins), str(immediate)], data=[cells], ap=ap,
                    fp=fp, extensions=[True]*3, steps=1)

    operands = [zero, one, negative, high, p, q, r, None]
    for flags in (0x4830, 0x4850, 0x4030, 0x4050, 0x1c830, 0x1c850):
        word = instruction(flags, 0, 1, 2)
        for i, a in enumerate(operands):
            for j, b in enumerate(operands):
                for hole in range(3):
                    cells = [a, b]
                    cells.insert(hole, None)
                    yield f"inverse/{flags}/{i}/{j}/{hole}", scenario(word, cells, 0), None

    choose = random.Random(234).choice
    values = [None, zero, one, negative, high, wide, p, {"ptr": [1, 3]}, {"ptr": [0, 0]}]
    for i in range(2500):
        pc = choose([0, 0, 0, 1, 2, 4])
        res = choose([0, 1, 2]) if pc != 4 else 0
        opcode = choose([0, 0, 1, 2, 4, 4, 4])
        ap = choose([0, 0, 1, 2])
        regs = choose([0, 1, 2, 3])
        src = choose([0, 1, 2, 4])
        dst, op0, op1 = [choose(range(-2, 3)) for _ in range(3)]
        if src == 1:
            op1 = 1
        if opcode == 1:
            dst, op0, regs, ap = 0, 1, 0, 0
        if opcode == 2:
            dst, op1, regs, src, res, pc = -2, -1, 1, 2, 0, 1
        flags = regs | src << 2 | res << 5 | pc << 7 | ap << 10 | opcode << 12
        cells = [choose(values) for _ in range(6)]
        word = instruction(flags, dst, op0, op1)
        yield f"seed234/{i}", scenario(word, cells, choose([2, 3]), choose([2, 3]),
                                       choose([0, 1, vm.P-1, vm.MAX_WORD])), None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fixtures", action="store_true", help="only compare pinned Rust traces")
    parser.add_argument("--lean-bin", help="invoke lean directly in an already built LEAN_PATH")
    parser.add_argument("--rounds", type=int, default=64, help="five random scenarios per round")
    parser.add_argument("--stress", action="store_true", help="add type, flag, alias and overflow cases")
    parser.add_argument("--contracts", type=Path,
                        help="directory with execution.json.gz and modern.json.gz for contract frames")
    args = parser.parse_args()
    if args.rounds < 0:
        parser.error("rounds must be nonnegative")
    if args.fixtures and (args.contracts or args.stress):
        parser.error("--contracts and --stress require the live Lean oracle")
    cases = list(corpus())
    if not args.fixtures:
        cases.extend(recurrence())
        cases.extend(hairy_cairo())
        cases.extend(generated(args.rounds))
        cases.extend(blake_limits())
        cases.extend(operand_prefixes())
        cases.extend(indirect_prefixes())
        if args.stress:
            cases.extend(stress())
            cases.extend(operand_aliases())
        if args.contracts:
            cases.extend(contracts(args.contracts))
    references = [None] * len(cases) if args.fixtures else oracle(cases, args.lean_bin)
    stats = Counter()
    for (name, scenario, rust), lean in zip(cases, references, strict=True):
        for label, reference in [("Rust", rust), ("Lean", lean)]:
            if reference is not None:
                for fast in [False, True]:
                    compare(f"{label}/{name}", scenario, reference, fast)
                stats[label] += 1
        verdict = (lean or rust)[-1][0]
        if name.startswith(("contract/", "recur/", "hc/")) and verdict != "executed":
            raise AssertionError(f"expected complete execution for {name}")
        stats[verdict] += 1
    print("CPU differential, traced reference, traced fast, grouped and live class:", dict(stats))


if __name__ == "__main__":
    main()
