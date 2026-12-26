"""Check finite traces produced by the actual C library with tools/lean_trace.lean."""
import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import tempfile

import lean
import proof


def witness(scenario):
    result = lean.vm.run(scenario, fast=True)
    if result != lean.vm.run(scenario) or result["done"] + 1 != len(result["registers"]):
        raise AssertionError("C trace mismatch")
    request = lean.request(scenario)
    trace = lean.trace(scenario, result["registers"], result["memory"])
    if result["error"]:
        stage = "decode" if result["error"] == "invalid_instruction" else "step"
        trace.append(["rejected", stage, result["error"]])
    else:
        trace.append(["executed"])
    return dict(request, observed=trace)


def bind_contracts(path, cases):
    """Tie each raw C host run to the same CPU witness checked by Lean.

    The caller built CPU inputs with the Python host. Re-run from just the
    class, calldata and storage in cvm_frame, without the witness cells.
    """
    import frames
    import native

    table = native.new_table()
    if not table:
        raise MemoryError("Pedersen table")
    try:
        for (name, contract, call, storage, _), (label, claim, _) in zip(
                frames.workloads(path), cases, strict=True):
            if label != f"contract/{name}":
                raise AssertionError(f"expected contract/{name}, got {label}")
            frame = frames.Frame(contract, call, storage)
            host = native.Native(contract, call, storage, frame, table)
            try:
                count = host.run(trace=True)
                # Verify every host cell, syscall count, gas, event and storage
                # effect against the separate interpreter and captured call.
                frame.run()
                host.verify(frame)
                regs = [host.trace[i].row() for i in range(count)] + [lean.vm.regs(host.v).row()]
                memory = [[lean.vm.read(host.v, lean.vm.Addr(s, i)).export()
                           for i in range(lean.vm.size(host.v, s))]
                          for s in range(len(frame.data) + 1)]
                trace = lean.trace(frame.scenario(), regs, memory) + [["executed"]]
                if trace != claim["observed"]:
                    raise AssertionError(f"{name} host differs from CPU witness")
            finally:
                host.close()
    finally:
        native.free_table(table)


def mutations():
    """Keep each trace parseable and falsify one claim at a time."""
    scenario = dict(program=[str(lean.instruction(0x4804)), "9"],
                    data=[[{"felt": "1"}]], ap=1, fp=0, steps=1,
                    extensions=[False]*3)
    good = witness(scenario)
    for change in ["register", "wrong", "absent", "extra", "budget", "verdict"]:
        bad = deepcopy(good)
        trace = bad["observed"]
        if change == "register":
            trace[3][-1][1] = "3"
        elif change == "wrong":
            trace[4][-1][1] = ["felt", "10"]
        elif change == "absent":
            trace[4].pop()
        elif change == "extra":
            trace[4].append([["1", "2"], ["felt", "42"]])
        elif change == "budget":
            bad["steps"] += 1
        else:
            trace[-1] = ["rejected", "step", "assertion_failed"]
        yield change, bad
    # All reported public bindings agree with memory, but their addresses
    # do not match the request. The trace decoder alone cannot detect this.
    output = witness(dict(scenario, public_output=[[1, 1]]))
    for name, cells in [("omitted output", []), ("shifted output", [good["observed"][4][-2]]),
                        ("extra output", good["observed"][4][-2:])]:
        bad = deepcopy(output)
        bad["observed"][6] = cells
        yield name, bad
    # An empty program label agrees with every memory, even when the
    # instruction at the initial PC is outside that claimed program.
    empty = deepcopy(good)
    for key in ["initial", "observed"]:
        empty[key][2][1] = []
    yield "empty program", empty
    # Two steps have been budgeted. The first succeeds and the next fetch
    # fails. A different rejection class must not validate the same prefix.
    failed = witness(dict(scenario, steps=2))
    if failed["observed"][-1] != ["rejected", "step", "missing_cell"]:
        raise AssertionError("unexpected missing-fetch outcome")
    failed["observed"][-1][2] = "assertion_failed"
    yield "error class", failed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lean-bin", help="invoke lean directly with an already built LEAN_PATH")
    parser.add_argument("--rounds", type=int, default=16)
    parser.add_argument("--contracts", type=Path,
                        help="directory with execution.json.gz and modern.json.gz for contract frames")
    args = parser.parse_args()
    if args.rounds < 0:
        parser.error("rounds must be nonnegative")
    runs = [*lean.corpus(), *lean.recurrence(), *lean.hairy_cairo(), *lean.blake_limits(), *proof.witnesses(),
            *lean.generated(args.rounds)]
    if args.contracts:
        runs.extend(lean.contracts(args.contracts))
    cases = [(name, witness(s), "accepted") for name, s, _ in runs]
    if args.contracts:
        bind_contracts(args.contracts, [case for case in cases if case[0].startswith("contract/")])
    cases.extend((name, request, "rejected") for name, request in mutations())
    command = [args.lean_bin] if args.lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "witnesses.jsonl"
        with path.open("w") as f:
            for _, request, _ in cases:
                print(json.dumps(request), file=f)
        program = lean.BASE / "tools/lean_trace.lean"
        result = subprocess.run(command + ["--run", program, path], cwd=lean.ROOT,
                                stdout=subprocess.PIPE, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout[-2000:])
    for (name, _, expected), got in zip(cases, result.stdout.splitlines(), strict=True):
        if got != expected:
            raise AssertionError(f"{name} was {got}, expected {expected}")
    print(f"Lean accepted {len(runs)} C witnesses and rejected {len(cases)-len(runs)} mutations")


if __name__ == "__main__":
    main()
