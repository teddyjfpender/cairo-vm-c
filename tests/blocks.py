"""Check complete, partially committed and repeated blocks on live classes."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench/contracts"))
from blockhost import Block, host
from blockwork import CAPACITY, KINDS, block, digest, execute, prepare
from frames import check
import trades


def compare(chain, kind, count):
    rows, _ = block(chain, kind, count)
    calls = [chain.envelope(tx) for tx in rows]
    initial = chain.snapshot()
    machine = host(chain, True)
    try:
        job = Block(machine, calls, chain.account)
        job.perform(capture=True)
        if trades.count_heap:
            before = trades.heap_calls()
            job.perform()
            job.perform()
            check(trades.heap_calls() == before, "heap calls on a warmed block")
        else:
            job.perform()
        for i, tx in enumerate(rows):
            check(job.receipts[i] == execute(chain, tx), ("independent execution", kind, i))
        print(kind, digest(job.receipts))
        if kind == "payments":
            # Commit tx 0, execute the first call of tx 1, then dispatch
            # an unknown selector. Its writes must roll back even when
            # the sender's balance was credited in the committed prefix.
            sender, asset = rows[1][0][:2]
            broken = [rows[0], [*rows[1], (sender, asset, 0, [])], *rows[2:]]
            bad = Block(machine, broken, False)
            prefix = bad.perform(capture=True, expected_error=(b"missing_cell", 1))
            check(prefix == job.receipts[:1], "bad prefix")
            committed = {(a, k): v for a, k, v in prefix[0]["writes"]}
            for a, k in job.state:
                check(machine.read(a, k) == committed.get((a, k), initial[a].get(k, 0)),
                      "rollback or skipped suffix")
            job.perform()
    finally:
        machine.close()
        chain.state = initial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("openzeppelin", type=Path)
    parser.add_argument("account", type=Path)
    parser.add_argument("--seed", type=int, default=218)
    parser.add_argument("--count", type=int, choices=range(3, CAPACITY+1), default=8, metavar="N")
    args = parser.parse_args()
    chain = prepare(args)
    try:
        for kind in KINDS:
            compare(chain, kind, args.count)
    finally:
        chain.close()
    if trades.count_heap:
        print("two further blocks per workload without linked C heap calls")


if __name__ == "__main__":
    main()
