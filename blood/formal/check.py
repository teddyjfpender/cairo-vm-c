"""Prove each negated obligation unsatisfiable, with one non-vacuity check per case."""

import argparse
import ctypes as c
from ctypes.util import find_library
from pathlib import Path
import shutil
import subprocess

import chain
import fees
import journal
import metering
import transaction

HERE = Path(__file__).resolve().parent


def solve(query):
    if shutil.which("z3"):
        return subprocess.run(["z3", "-in"], check=True, text=True, input=query,
                              capture_output=True, timeout=90).stdout
    # Z3's SMT-LIB frontend is also distributed without the z3 executable.
    z = c.CDLL(find_library("z3") or "libz3.so")
    ptr = c.c_void_p
    z.Z3_mk_config.restype = z.Z3_mk_context.restype = ptr
    z.Z3_mk_context.argtypes = z.Z3_del_config.argtypes = z.Z3_del_context.argtypes = [ptr]
    run = z.Z3_eval_smtlib2_string
    run.restype = c.c_char_p
    run.argtypes = [ptr, c.c_char_p]
    config = z.Z3_mk_config()
    context = z.Z3_mk_context(config)
    z.Z3_del_config(config)
    try:
        return run(context, query.encode("ascii")).decode("ascii")
    finally:
        z.Z3_del_context(context)


def verify(name, declarations, cases, output):
    queries, expected, labels = ["(set-option :timeout 30000)", declarations], [], []
    for label, assumptions, goal in cases:
        # A proof with contradictory preconditions must fail this check.
        queries.extend([f"; {label}", "(push)", f"(assert {assumptions})", "(check-sat)",
                        f"(assert (not {goal}))", "(check-sat)", "(pop)"])
        expected.extend(["sat", "unsat"])
        labels.extend([label + " precondition", label])
    query = "\n".join(queries) + "\n"
    if output is not None:
        output.mkdir(exist_ok=True, parents=True)
        (output / f"{name}.smt2").write_text(query)
    if not expected:
        raise ValueError(f"no obligations for {name}")
    for label, want, got in zip(labels, expected, solve(query).split(), strict=True):
        if got != want:
            raise ValueError(f"{name}: {label} expected {want}, got {got}")
    print(f"{name}: {len(cases)} obligations discharged, all premises satisfiable")
    return len(cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emit", type=Path, help="also write standalone SMT-LIB queries")
    args = parser.parse_args()
    count = 0
    for suite in (fees, journal, transaction, metering, chain):
        for name, declarations, cases in suite.proofs(HERE.parent):
            count += verify(name, declarations, cases, args.emit)
    print(f"{count} obligations discharged")


if __name__ == "__main__":
    main()
