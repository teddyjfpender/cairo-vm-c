"""Run one ERC20 transfer at every gas boundary on three hosts.

The transfer runs once with ample gas on the Python reference host, which
records the gas left at each syscall. A syscall with less gas than its
price gets Blockifier's answer: unchanged gas, a failure flag and the word
'Out of gas' in a new segment. For each syscall the starting gas one below
and at its price, plus the least starting gas that succeeds and the one
below it, then run on the Python host, the C host and a Rust host. All
three must agree on the panic words, steps, syscall count, return, gas
left and storage writes. Lean issue #237 is the source of this check.
"""
import argparse
from collections import Counter, defaultdict
import ctypes as c
import os
from pathlib import Path

from frames import DEBIT, ROOT, check, vm
from routes import Chain, Revert, UNIT, balance_slot, new_table, selector
from trades import Native, bind, execute, failure, rewind, rust_run, transaction
import transfers

TOKEN, SENDER, RECIPIENT = 0x7070, 0x5150, 0x6160


use_exact = bind("gas_exact", None, vm.Ptr, vm.Word)
panic_gas = bind("panic_gas", c.c_int, vm.Ptr, c.POINTER(vm.Word))


class Ledger(Chain):
    """One token and two wallets on the Python host."""

    def __init__(self, image):
        self.steps = self.calls = 0
        self.syscalls = Counter()
        self.writes, self.results, self.events = [], [], []
        self.table = new_table()
        self.images = {TOKEN: image}
        self.state = {TOKEN: defaultdict(int)}
        self.state[TOKEN][balance_slot(SENDER)] = 50 * UNIT
        self.account = self.context = self.witnesses = None
        self.journal = None
        self.observe = lambda frame: setattr(self, "journal", frame.journal)

    def run(self, gas):
        self.steps = self.calls = 0
        self.syscalls = Counter()
        self.writes, self.results, self.events = [], [], []
        saved = {k: dict(v) for k, v in self.state.items()}
        try:
            out, left = self.invoke(SENDER, TOKEN, "transfer", [RECIPIENT, UNIT, 0], gas)
            outcome = dict(output=out, gas=left, writes=self.writes, events=self.events)
        except Revert as e:
            self.state = {k: defaultdict(int, v) for k, v in saved.items()}
            outcome = dict(panic=[int.from_bytes(x, "big") for x in e.args[1]], gas=e.args[2])
        self.state = {k: defaultdict(int, v) for k, v in saved.items()}
        outcome.update(steps=self.steps, syscalls=sum(self.syscalls.values()))
        return outcome


def native(host, gas):
    use_exact(host.r, gas)
    keys = [balance_slot(a)+d for a in (SENDER, RECIPIENT) for d in (0, 1)]
    before = [host.read(TOKEN, k) for k in keys]
    call = transaction([(SENDER, TOKEN, selector("transfer"), [RECIPIENT, UNIT, 0])])
    rc = execute(host.r, call, 1, c.byref(host.output))
    r = host.receipt()
    outcome = dict(steps=r["steps"], syscalls=r["syscalls"])
    if rc:
        check(vm.error(rc) == b"assertion_failed" and not (r["writes"] or r["events"] or r["results"]),
              ("C", gas, vm.error(rc)))
        check(before == [host.read(TOKEN, k) for k in keys], ("leaked state", gas))
        left = vm.Word()
        check(panic_gas(host.r, c.byref(left)), "expected contract panic")
        outcome["gas"] = left.value
        count = vm.Word()
        words = failure(host.r, c.byref(count))
        outcome["panic"] = [int(words[i]) for i in range(count.value)]
    else:
        (_, _, _, left, _, out), = r["results"]
        outcome.update(output=out, gas=left, writes=r["writes"], events=r["events"])
    return outcome


def rust(binary, chain, gas):
    result = rust_run(binary, chain, chain.state, [[(SENDER, TOKEN, selector("transfer"),
                                                     [RECIPIENT, UNIT, 0])]], 0, gas=gas)
    r, = result["receipts"]
    outcome = dict(steps=r["steps"], syscalls=r["syscalls"])
    if "panic" in r:
        check(not (r["writes"] or r["events"] or r["results"]), "Rust kept effects of a failed call")
        outcome["gas"] = int(r["panic_gas"])
        outcome["panic"] = list(map(int, r["panic"]))
    else:
        (_, _, _, left, _, out), = r["results"]
        outcome.update(output=list(map(int, out)), gas=int(left),
                       writes=[tuple(map(int, w)) for w in r["writes"]],
                       events=[(int(a), list(map(int, k)), list(map(int, d)))
                               for a, k, d in r["events"]])
    return outcome


def boundaries(ledger, ample):
    ok = ledger.run(ample)
    check("output" in ok and ledger.journal, "the transfer must succeed with ample gas")
    journal = ledger.journal
    points = {0, 1}
    for entry in ledger.journal:
        used = ample - entry["request"][1]
        price = DEBIT[entry["name"]]
        points.update((used + price - 1, used + price))
    # The least starting gas that succeeds, by bisection on the Python host.
    low, high = 0, ample
    while high - low > 1:
        mid = (low + high) // 2
        low, high = (low, mid) if "output" in ledger.run(mid) else (mid, high)
    points.update((low, high))
    return sorted(x for x in points if x >= 0), journal, high


def main():
    p = argparse.ArgumentParser(description=__doc__)
    inputs = p.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--openzeppelin", type=Path, help="compiled ERC20Upgradeable CASM")
    inputs.add_argument("--mainnet", type=Path, help="pinned archive directory with the STRK class")
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    p.add_argument("--live", type=Path, default=target / "release/live")
    args = p.parse_args()
    image = transfers.load(args)
    ledger = Ledger(image)
    host = None
    try:
        points, journal, threshold = boundaries(ledger, 10**7)
        host = Native(ledger)
        print("syscalls at ample gas:", ", ".join(e["name"] for e in journal))
        failed = 0
        for gas in points:
            rewind(host.r)
            python = ledger.run(gas)
            c_host = native(host, gas)
            rust_host = rust(args.live, ledger, gas)
            check(c_host == python, ("C", gas, c_host, python))
            check(rust_host == python, ("Rust", gas, rust_host, python))
            panic = python.get("panic")
            word = panic and panic[0].to_bytes(32, "big").lstrip(b"\0").decode(errors="replace")
            failed += panic is not None
            if gas == threshold - 1:
                # Retry immediately, without rewinding the failed transaction.
                check(native(host, threshold) == ledger.run(threshold), "retry after rollback")
            print(f"{gas:>9} {python['steps']:>4} steps {python['syscalls']:>2} syscalls  "
                  + (f"panic {word!r}, {python['gas']} gas left" if panic else f"ok, {python['gas']} gas left"))
        print(f"Python, C and Rust agree at {len(points)} starting gas values, {failed} of them failures")
    finally:
        if host:
            host.close()
        ledger.close()


if __name__ == "__main__":
    main()
