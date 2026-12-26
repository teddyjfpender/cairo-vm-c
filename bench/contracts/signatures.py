"""Time the signed Argent transfer with a new signature in every transaction.

The class, calldata and prestate are those of captured.py. The account's
owner is replaced with a test key, and both token balances are raised so
that a batch can repeat the transfer. Each transaction hash is new, so no
signature point recurs. The account key does, as it would for a real user.
"""
import argparse
import ctypes as c
import json
import os
from pathlib import Path
from random import Random
import statistics
import time

from captured import Capture
from frames import check, vm
from native import bases_free, bases_new, bases_stats, curve_free, curve_new
from routes import balance_slot
from trades import (Context, Native, compare_receipts, context, execute, rewind, rust_run,
                    transaction, use_curve)

P = 2**251 + 17*2**192 + 1
ORDER = 0x800000000000010FFFFFFFFFFFFFFFFB781126DCAE7B2321E66A241ADC64D2F
G = (0x1EF15C18599971B7BECED415A40F0C7DEACFD9B0D1819E03D723D8BC943CFCA,
     0x5668060AA49730B7BE4801DF46EC62DE53ECD11ABE43A32873000C36E8DC1F)


def add(a, b):
    if a is None:
        return b
    if a == b:
        slope = (3*a[0]*a[0]+1) * pow(2*a[1], -1, P)
    else:
        slope = (a[1]-b[1]) * pow(a[0]-b[0], -1, P)
    x = (slope*slope-a[0]-b[0]) % P
    return x, (slope*(a[0]-x)-a[1]) % P


POWERS = [G]
while len(POWERS) < 252:
    POWERS.append(add(POWERS[-1], POWERS[-1]))


def multiply(n):
    out = None
    for i, q in enumerate(POWERS):
        if n >> i & 1:
            out = add(out, q)
    return out


def sign(rng, key, message):
    while True:
        k = rng.randrange(1, ORDER)
        r = multiply(k)[0]
        if not 0 < r < 2**251:
            continue
        s = pow(k, -1, ORDER) * (message + r*key) % ORDER
        if s and pow(s, -1, ORDER) < 2**251:
            return r, s


def prepare(chain, rng, batches, size):
    key = rng.randrange(1, ORDER)
    owner = multiply(key)[0]
    slots = [k for k, v in chain.state[chain.context.sender].items() if v]
    check(len(slots) == 1, "expected only the owner in account storage")
    chain.state[chain.context.sender][slots[0]] = owner
    for token in chain.state:
        if token != chain.context.sender:
            chain.state[token][balance_slot(chain.context.sender)] = 10**30
    out = []
    for _ in range(batches*size):
        message = rng.randrange(2**251)
        out.append(chain.context._replace(tx_hash=message, signature=sign(rng, key, message)))
    return out


def export(chain, meta):
    row = {k: str(v) for k, v in meta._asdict().items() if k != "signature"}
    row["signature"] = list(map(str, meta.signature))
    row["points"] = [[str(int(x)), str(int(y))]
                     for x, y in zip(chain.witnesses[::2], chain.witnesses[1::2])]
    return row


class Arm:
    def __init__(self, chain, calls, contexts, size, curve=None, bases=None):
        self.host = Native(chain)
        use_curve(self.host.r, curve, bases)
        self.calls = [transaction([call]) for call in calls]
        self.contexts = [Context.parse(x, chain.witnesses) for x in contexts]
        self.size, self.batch = size, 0
        self.times = dict(wall_ns=[], process_ns=[])

    def receipts(self):
        """Run batch zero and return every receipt."""
        rewind(self.host.r)
        out = []
        for meta in self.contexts[:self.size]:
            context(self.host.r, meta)
            for call in self.calls:
                check(not execute(self.host.r, call, 1, c.byref(self.host.output)), "signed call")
                out.append(self.host.receipt())
        self.batch = 1
        return out

    def sample(self):
        begin = self.batch*self.size
        rows = self.contexts[begin:begin+self.size]
        check(len(rows) == self.size, "contexts exhausted")
        output = c.byref(self.host.output)
        rewind(self.host.r)
        wall = time.perf_counter_ns()
        cpu = time.process_time_ns()
        for meta in rows:
            context(self.host.r, meta)
            for call in self.calls:
                if execute(self.host.r, call, 1, output):
                    raise ValueError("signed call failed during timing")
        self.times["process_ns"].append(time.process_time_ns() - cpu)
        self.times["wall_ns"].append(time.perf_counter_ns() - wall)
        self.batch += 1


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("--live", type=Path, required=True, help="Rust host built from bench/rust")
    p.add_argument("--samples", type=int, default=21)
    p.add_argument("--size", type=int, default=16, help="transactions per sample")
    p.add_argument("--stages", choices=("validate", "all"), default="all")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if args.samples < 1 or args.size < 1:
        p.error("samples and size must be positive")
    if hasattr(os, "sched_setaffinity"):
        os.sched_setaffinity(0, {max(os.sched_getaffinity(0))})
    chain = Capture(args.fixtures)
    curve, bases = curve_new(), bases_new(128)
    check(curve and bases, "curve tables")
    contexts = prepare(chain, Random(0x218), args.samples+1, args.size)
    calls = chain.calls_in[:1 if args.stages == "validate" else 3]
    arms = dict(C=Arm(chain, calls, contexts, args.size),
                C_tables=Arm(chain, calls, contexts, args.size, curve, bases))
    want = arms["C"].receipts()
    check(arms["C_tables"].receipts() == want, "tables changed a receipt")
    check(all(r["results"][-1][-1] == [int.from_bytes(b"VALID", "big")]
              for r in want[::len(calls)]), "signature validation")
    peers = {"Rust": None, **{k: a.sample for k, a in arms.items()}}
    result = rust_run(args.live, chain, chain.state, [[x] for x in calls]*args.size, args.samples,
                      contexts=[export(chain, x) for x in contexts], peers=peers)
    report = compare_receipts(result, want)
    report.update((k, a.times) for k, a in arms.items())
    hits, built = vm.Word(), vm.Word()
    bases_stats(bases, c.byref(hits), c.byref(built))
    check(built.value == 1 and hits.value >= args.size*args.samples, "only the account key recurs")
    report["steps"] = sum(r["steps"] for r in want)
    print("steps per transaction", report["steps"]/args.size)
    for name in ("Rust", "Rust_with_load", "C", "C_tables"):
        row = sorted(x/args.size/1000 for x in report[name]["wall_ns"])
        ratio = statistics.median(a/b for a, b in zip(report[name]["wall_ns"],
                                                      report["C_tables"]["wall_ns"], strict=True))
        print(f"{name:15} p50 {statistics.median(row):8.1f} us  p95 {row[-(-95*len(row)//100)-1]:8.1f} us"
              f"  {ratio:5.2f} x C_tables")
    if args.json:
        args.json.write_text(json.dumps(report, indent=1) + "\n")
    for arm in arms.values():
        arm.host.close()
    chain.close()
    curve_free(curve)
    bases_free(bases)


if __name__ == "__main__":
    main()
