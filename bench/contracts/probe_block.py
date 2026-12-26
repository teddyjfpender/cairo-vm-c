"""Optional Callgrind probe for one cold-cache block on a prepared snapshot."""
import argparse
from pathlib import Path

from blockhost import Block, host, load
from blockwork import CAPACITY, KINDS, block, digest, prepare


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path)
    p.add_argument("openzeppelin", type=Path)
    p.add_argument("account", type=Path)
    p.add_argument("kind", choices=KINDS)
    p.add_argument("count", type=int, choices=range(1, CAPACITY+1), metavar="N")
    p.add_argument("--seed", type=int, default=218)
    p.add_argument("--unshared", action="store_true")
    args = p.parse_args()
    chain = prepare(args)
    try:
        txs, swaps = block(chain, args.kind, args.count)
        machine = host(chain, not args.unshared)
        try:
            job = Block(machine, [chain.envelope(tx) for tx in txs], chain.account)
            job.perform(capture=True)
            job.perform(probe=load("count-block.so"))
            print(args.kind, args.count, swaps, sum(r["steps"] for r in job.receipts),
                  digest(job.receipts))
        finally:
            machine.close()
    finally:
        chain.close()


if __name__ == "__main__":
    main()
