"""A completed two-hop swap must disappear if a later call in its transaction fails."""
import argparse
import ctypes as c
from pathlib import Path

from frames import check, vm
from routes import Chain, OWNER, Revert, UNIT, balance_slot, selector
from trades import Native, bind, compare_receipts, failure, rust_run

panic_gas = bind("panic_gas", c.c_int, vm.Ptr, c.POINTER(vm.Word))


def check_c(host, calls, expected, committed, touched):
    host.verify(calls, None)
    result = host.receipt()
    count, gas = vm.Word(), vm.Word()
    check(panic_gas(host.r, c.byref(gas)), "expected a contract panic")
    payload = failure(host.r, c.byref(count))
    result.update(panic_gas=gas.value, panic=[int(payload[i]) for i in range(count.value)])
    check(result == expected, ("C failed receipt", result, expected))
    for address, key in touched:
        check(host.read(address, key) == committed[address].get(key, 0),
              ("leaked provisional write or lost prefix", address, key))


def run(chain, binary, reverse):
    initial = chain.snapshot()
    first, swap = [chain.transaction(i, 1, reverse=reverse) for i in (0, 1)]
    user, asset = swap[0][:2]
    host = Native(chain, True, cache_entries=512)
    try:
        prefix = chain.execute(first)
        host.verify(first, prefix)
        committed = chain.snapshot()
        before = chain.balance(asset, user)
        # Affordable until the swap debits UNIT. The fifth call must see
        # earlier writes from the same transaction to return this panic.
        extra = (user, asset, selector("transfer"), [OWNER, before, 0])
        attempted = chain.execute(swap)
        check(chain.balance(asset, user) == before - UNIT, "missing provisional debit")
        check(len(attempted["writes"]) == 44 and len(attempted["events"]) == 8,
              "missing provisional effects")
        try:
            chain.invoke(*extra)
        except Revert as e:
            check(e.args[1] == [b"ERC20: insufficient balance"], e)
            failed = dict(steps=chain.steps, calls=chain.calls, syscalls=sum(chain.syscalls.values()),
                          panic=[int.from_bytes(word, "big") for word in e.args[1]],
                          panic_gas=e.args[2], results=[], writes=[], events=[])
        else:
            raise AssertionError("overspend succeeded")
        touched = {(a, k) for receipt in (prefix, attempted) for a, k, _ in receipt["writes"]}
        touched.update((asset, balance_slot(OWNER)+i) for i in (0, 1))
        bad = [*swap, extra]
        check_c(host, bad, failed, committed, touched)

        # Only the Python reference uses an explicit snapshot rollback.
        # Retry on the same C worker and Rust chain without a state reset.
        chain.state = committed
        retry = chain.execute(swap)
        check(retry == attempted, "retry changed the successful swap")
        host.verify(swap, retry)
        result = rust_run(binary, chain, initial, [first, bad, swap], 0)
        got = result["receipts"].pop(1)
        got["panic"] = list(map(int, got["panic"]))
        got["panic_gas"] = int(got["panic_gas"])
        check(got == failed, ("Rust failed receipt", got, failed))
        compare_receipts(result, [prefix, retry])
        print("reverse" if reverse else "forward", failed["steps"], "steps,",
              failed["calls"], "frames, discarded 44 writes and 8 events, retry matched")
    finally:
        host.close()
        chain.state = initial


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path)
    p.add_argument("openzeppelin", type=Path)
    p.add_argument("--live", type=Path, required=True)
    p.set_defaults(account=None, traders=32)
    args = p.parse_args()
    chain = Chain(args)
    try:
        chain.setup()
        for reverse in (False, True):
            run(chain, args.live, reverse)
    finally:
        chain.close()


if __name__ == "__main__":
    main()
