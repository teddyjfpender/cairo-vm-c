"""First-pass ERC20 transfer timings with fresh full-width addresses."""
import argparse
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import random
import statistics
import time

from frames import ROOT, check, checked, read_archive, vm
from routes import Image, UNIT, balance_slot, free_table, new_table, selector
from trades import Native, cache_clear, compare_receipts, execute, rewind, rust_run, transaction


def load(args):
    if args.openzeppelin:
        return Image(args.openzeppelin, "ERC20")
    capture = read_archive(args.mainnet, "execution")
    modern = read_archive(args.mainnet, "modern")["20061000.json"]
    root = modern["traces"][0]["trace_root"]
    token = root["execute_invocation"]["calls"][0]
    return Image.from_archive(capture["classes"][token["class_hash"]]["class"])


class Wallets:
    def __init__(self, seed):
        self.rng = random.Random(seed)
        self.used = set()

    def address(self):
        while True:
            value = self.rng.randrange(1, (1 << 251) - 256)
            if value not in self.used:
                self.used.add(value)
                return value


class Batch:
    account = None

    def __init__(self, image, table, wallets, payments, mode):
        # These are public synthetic addresses. The sampler never uses the
        # same account or contract in a later sample, including warmups.
        self.table = table
        self.token = wallets.address()
        self.images = {self.token: image}
        balances = {}
        rng = wallets.rng

        def wallet(low, high):
            address = wallets.address()
            balances[address] = rng.randrange(low*UNIT, high*UNIT)
            return address

        def send(sender, recipient, amount):
            return [(sender, self.token, selector("transfer"), [recipient, amount, 0])]

        self.warmup = send(wallet(100, 500), wallet(1, 100), UNIT)
        self.txs = []
        if mode == "unique":
            for _ in range(payments):
                self.txs.append(send(wallet(100, 10000), wallet(0, 500),
                                     rng.randrange(1, 100*UNIT)))
        else:
            sender = wallet(100, 10000)
            for _ in range(payments):
                # Each intermediate wallet can only fund its payment
                # after receiving the preceding transfer.
                recipient = wallet(2, 3)
                self.txs.append(send(sender, recipient, rng.randrange(20*UNIT, 21*UNIT)))
                sender = recipient

        self.slots = {a: balance_slot(a) for a in balances}
        self.state = {self.token: self.storage(balances)}
        check(len(self.state[self.token]) == 2*len(balances), "overlapping storage slots")
        self.effects = []
        for tx in self.txs:
            sender, _, _, (recipient, amount, _) = tx[0]
            balances[sender] -= amount
            balances[recipient] += amount
            check(balances[sender] >= 0, "insufficient balance")
            expected = self.storage({a: balances[a] for a in (sender, recipient)})
            self.effects.append(expected)
        self.final = self.storage(balances)

    def storage(self, balances):
        result = {}
        for address, value in balances.items():
            slot = self.slots[address]
            result[slot] = value % (1 << 128)
            result[slot+1] = value >> 128
        return result

    def verify(self, host, i, actual):
        sender, token, method, (recipient, amount, _) = self.txs[i][0]
        event = (token, [selector("Transfer"), sender, recipient], [amount, 0])
        check(actual["calls"] == 1 and actual["events"] == [event], ("event", i))
        result, = actual["results"]
        check(result[:3] == (sender, token, method) and result[-1] == [1], ("return", i))
        writes = actual["writes"]
        expected = self.effects[i]
        check(len(writes) == len(expected) and all(a == token for a, _, _ in writes)
              and {k: v for _, k, v in writes} == expected, ("balance changes", i))
        for key, value in expected.items():
            check(host.read(token, key) == value, ("storage", i))

    def native(self, cache_entries=0):
        host = Native(self, bool(cache_entries), cache_entries=cache_entries)
        try:
            warmup = transaction(self.warmup)
            checked(execute(host.r, warmup, 1, c.byref(host.output)))
            # Native.sample restores storage before starting the clock.
            measured = host.sample(self.txs, 1, bool(cache_entries))
            last = host.receipt()
            stats = host.stats() if cache_entries else None
            for key, value in self.final.items():
                check(host.read(self.token, key) == value, "timed final balance")
            rewind(host.r)
            if cache_entries:
                cache_clear(host.cache)
            receipts = []
            for i, tx in enumerate(self.txs):
                call = transaction(tx)
                checked(execute(host.r, call, 1, c.byref(host.output)))
                actual = host.receipt()
                self.verify(host, i, actual)
                receipts.append(actual)
            for key, value in self.final.items():
                check(host.read(self.token, key) == value, "replayed final balance")
            check(last == receipts[-1], "timed last transfer receipt")
            if cache_entries:
                check(host.stats() == stats, "replayed pair-cache counts")
            return measured, receipts, stats
        finally:
            host.close()


def setup_table(public_selector):
    wall, cpu = time.perf_counter_ns(), time.process_time_ns()
    if public_selector:
        prepare = vm.bind("pedersen_table_for_prefix", vm.Ptr, c.POINTER(vm.Felt))
        key = vm.Felt.parse(str(selector("ERC20_balances")))
        table = prepare(c.byref(key))
    else:
        table = new_table()
    check(table, "Pedersen table")
    return table, dict(process_ns=time.process_time_ns() - cpu, wall_ns=time.perf_counter_ns() - wall)


def run(args, image, table, selector_table=None):
    wallets = Wallets(args.seed)
    report = dict(seed=args.seed, mode=args.mode, payments=args.payments, samples=args.samples,
                  asset="OpenZeppelin" if args.openzeppelin else "STRK", cache_entries=args.cache_entries)
    rows = []
    for sample in range(args.samples):
        batch = Batch(image, table, wallets, args.payments, args.mode)
        if sample % 2 == 0:
            primary, receipts, _ = batch.native()
        rust = rust_run(args.live, batch, batch.state, batch.txs, 1, warmup=batch.warmup)
        if sample % 2:
            primary, receipts, _ = batch.native()
        check(report.setdefault("peer", rust["peer"]) == rust["peer"], "Rust peer changed")
        clocks = compare_receipts(rust, receipts)
        clocks["C"] = primary
        row = dict(rust_cache=rust["reuse_stats"][0], steps=sum(r["steps"] for r in receipts), wallets=len(batch.slots)-2,
                   digest=hashlib.sha256(json.dumps(batch.txs).encode()).hexdigest())
        if args.cache_entries:
            clocks["C_fresh"], cached, row["cache_hits_misses"] = batch.native(args.cache_entries)
            check(cached == receipts, "cache altered transfer receipts")
        if selector_table:
            batch.table = selector_table
            clocks["C_public_selector"], selected, _ = batch.native()
            check(selected == receipts, "public selector altered transfer receipts")
        rows.append(row)
        for label, values in clocks.items():
            arm = report.setdefault(label, dict(wall_ns=[], process_ns=[]))
            for clock in arm:
                arm[clock].extend(values[clock])
    report["batches"] = rows
    print(report["asset"], args.mode, args.samples, "fresh batches of", args.payments, "transfers")
    for clock in ("wall_ns", "process_ns"):
        def per_call(label):
            return statistics.median(report[label][clock]) / args.payments
        print(clock, "median ns/transfer", {k: round(per_call(k)) for k in clocks},
              "Rust/C", round(per_call("Rust") / per_call("C"), 2))
    if args.cache_entries:
        print("C_fresh hits/misses per batch", [r["cache_hits_misses"] for r in rows])
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    inputs = p.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--openzeppelin", type=Path, help="compiled ERC20Upgradeable CASM")
    inputs.add_argument("--mainnet", type=Path, help="pinned archive directory with the STRK class")
    p.add_argument("--mode", choices=("unique", "chain"), default="unique")
    p.add_argument("--seed", type=int, default=218)
    p.add_argument("--samples", type=int, default=7)
    p.add_argument("--payments", type=int, default=64)
    p.add_argument("--cache-entries", type=int, default=0)
    p.add_argument("--public-selector", action="store_true",
                   help="also time a separate table built with the ERC20_balances selector")
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    p.add_argument("--live", type=Path, default=target / "release/live")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if args.samples < 1 or not 1 <= args.payments <= 1024:
        p.error("use positive samples and 1 to 1024 payments")
    if args.cache_entries < 0 or args.cache_entries & (args.cache_entries - 1):
        p.error("cache entries must be zero or a power of two")
    image = load(args)
    table = selector_table = None
    setup = {}
    try:
        table, setup["C"] = setup_table(False)
        if args.public_selector:
            selector_table, setup["C_public_selector"] = setup_table(True)
            print("Pedersen table setup per arm", setup)
        report = run(args, image, table, selector_table)
        report["table_setup"] = setup
        if args.json:
            args.json.write_text(json.dumps(report, indent=2) + "\n")
    finally:
        image.close()
        free_table(table)
        free_table(selector_table)


if __name__ == "__main__":
    main()
