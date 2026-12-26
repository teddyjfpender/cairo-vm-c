"""Offline signed OpenZeppelin Invoke V3 calls on the eight Ekubo routes.

Test keys only. A synthetic ledger with no fee transfer or node admission.
Both engines use the window peer's full execution-info ABI and clocks.
"""
import argparse
from collections import Counter, defaultdict
from contextlib import closing, ExitStack
from copy import deepcopy
from hashlib import sha256
import json
import os
from pathlib import Path
from random import Random
import statistics
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))

import window
from window import archive, envelope, native, make_call, check, vm, hexes
from routes import Chain, selector, GAS, DIGEST, UNIT
from signatures import ORDER, multiply, sign


VALID = int.from_bytes(b"VALID", "big")
TRADERS = 32


class Market(Chain):
    def invoke(self, sender, addr, method, args, gas=GAS):
        # Use the account constructor to install each trader's public key.
        if method == "constructor" and addr in self.owners:
            args = [self.owners[addr]]
        return super().invoke(sender, addr, method, args, gas)


def prepare(market):
    rng = Random(218)
    market.keys = {a: rng.randrange(1, ORDER) for a in market.traders}
    market.owners = {a: multiply(k)[0] for a, k in market.keys.items()}
    check(len(set(market.owners.values())) == TRADERS, "duplicate owner")
    market.setup()
    rows = []
    for i, sender in enumerate(market.traders):
        public, _ = market.invoke(0, sender, "get_public_key", [])
        check(public == [market.owners[sender]], "wrong account owner")
        route = market.transaction(i, 8)
        call, = market.envelope(route)
        check(call[:3] == (0, sender, selector("__execute__")), "unexpected sender")
        tx = dict(type="INVOKE", version="0x3", sender_address=hex(sender), nonce="0x0", tip="0x0",
                  resource_bounds={key: dict(max_amount=hex(GAS), max_price_per_unit="0x100000000000")
                                   for key, _ in envelope.RESOURCES},
                  paymaster_data=[], account_deployment_data=[], nonce_data_availability_mode="L1",
                  fee_data_availability_mode="L1", calldata=list(map(hex, call[3])), signature=[])
        message = envelope.invoke_hash(tx)
        check(message < 2**251, "unsupported signing hash")
        tx["signature"] = list(map(hex, sign(rng, market.keys[sender], message)))
        rows.append(tx)
    check(len(set(map(envelope.invoke_hash, rows))) == TRADERS, "duplicate transaction")
    return rows


class LocalState:
    def syscall(self, at):
        # This is the complete local state. Previously untouched slots
        # are zero, including those a contract writes before reading.
        if self.read(at) == int.from_bytes(b"StorageWrite", "big"):
            self.storage.setdefault(self.read(at, 3), 0)
        super().syscall(at)


class CFrame(LocalState, window.CCall):
    pass


class RustFrame(LocalState, window.RustCall):
    pass


class Host:
    def __init__(self, market, constants, peer=None):
        self.market, self.peer = market, peer
        self.prices = window.Prices(constants, archive.CONSTANTS)
        raw = constants.read_bytes()
        check(sha256(raw).hexdigest() == archive.CONSTANTS, "constants checksum")
        self.k = json.loads(raw)["os_constants"]
        self.block = dict(block_number=1, timestamp=1700000000, sequencer_address="0x888")
        self.table = market.table
        self.pool = defaultdict(list)
        self.witness = (vm.Felt * 256)(*(vm.Felt.parse(str(x)) for x in archive.PRESET * 128))
        # Synthetic IDs identify distinct CASM images for the shared peer.
        images = list(dict.fromkeys(market.images.values()))
        self.classes = {hex(a): hex(images.index(image)+1) for a, image in market.images.items()}
        self.images = {hex(i+1): image for i, image in enumerate(images)}
        self.cache = native.cache_new(512) if not peer else None
        self.curve = native.curve_new() if not peer else None
        if not peer and not (self.cache and self.curve):
            self.close()
            raise MemoryError("curve or Pedersen table")

    def close(self):
        for vms in self.pool.values():
            for handle in vms:
                vm.free(handle)
        native.cache_free(self.cache)
        native.curve_free(self.curve)

    def image(self, key):
        return self.images[key]

    def invoke(self, call, path, phase, gas, parent_sierra=True):
        check(parent_sierra and gas >= self.prices.entry, "unsupported budget")
        raw = gas - self.prices.entry
        self.log.append(("enter", path, call["caller_address"], call["contract_address"],
                         call["entry_point_selector"], call["calldata"], raw))
        frame = (RustFrame if self.peer else CFrame)(self, call, path, phase, raw)
        frame.sierra, frame.usage = True, Counter()
        out, left, failed, steps, regs, stops = frame.execute()
        check(failed in (0, 1) and 0 <= left <= gas, (path, "invalid return"))
        call.update(is_reverted=bool(failed), result=list(map(hex, out)), events=frame.events)
        self.log.append(("return", path, out, left, failed, steps, regs, stops, frame.holes))
        check(phase == "validate" or not failed, ("unexpected revert", path, out))
        return out, left

    def run(self, tx):
        self.log, self.events, self.undo = [], [], {}
        self.tx = tx
        sender = int(tx["sender_address"], 16)
        check(self.nonces[sender] == int(tx["nonce"], 16), "nonce mismatch")
        self.identity = dict(transaction_hash=hex(envelope.invoke_hash(tx)))
        args = hexes(tx["calldata"])
        gas = int(tx["resource_bounds"]["l2_gas"]["max_amount"], 16)
        for phase in ("validate", "execute"):
            call = make_call(0, sender, selector("__" + phase + "__"),
                             self.classes[hex(sender)], args)
            budget = min(gas, self.k[phase + "_max_sierra_gas"])
            before = self.ns
            out, left = self.invoke(call, phase, phase, budget)
            gas -= budget - left
            if phase == "validate":
                self.validate_ns += self.ns - before
                check(not self.events and not self.undo and not call["calls"], "validation effects")
                if call["is_reverted"]:
                    return out
                check(out == [VALID], "missing VALID")
                self.nonces[sender] += 1

    def begin(self):
        self.storage = self.market.snapshot()
        self.ns = self.validate_ns = 0
        self.syscalls = Counter()
        self.nonces = dict.fromkeys(self.market.traders, 0)
        if self.peer:
            self.peer.block(1, True)
        else:
            native.cache_clear(self.cache)

    def finish(self):
        if self.peer:
            return self.peer.finish(1)
        hits, misses = vm.Word(), vm.Word()
        native.cache_stats(self.cache, hits, misses)
        return dict(entries=512, hits=hits.value, misses=misses.value)


def ledger(state):
    return sorted((a, k, v) for a, values in state.items() for k, v in values.items() if v)


def digest(x):
    return sha256(archive.encode(x)).hexdigest()


def reference(market):
    """Untimed routes.py execution independently checks the two pool swaps and balances."""
    initial = market.snapshot()
    try:
        receipts = [market.execute(market.transaction(i, 8)) for i in range(TRADERS)]
        return receipts, ledger(market.state)
    finally:
        market.state = initial


def controls(host, rows):
    host.begin()
    before = ledger(host.storage)
    logs = []
    for case in ("empty", "other signer", "amount", "tip"):
        tx = deepcopy(rows[0])
        if case == "empty":
            tx["signature"] = []
        elif case == "other signer":
            key = host.market.keys[host.market.traders[1]]
            signature = sign(Random(219), key, envelope.invoke_hash(tx))
            tx["signature"] = list(map(hex, signature))
        elif case == "amount":
            # [n_calls, token, transfer, n_args, recipient, low, high, ...]
            check(int(tx["calldata"][5], 16) == UNIT, "unexpected amount")
            tx["calldata"][5] = hex(UNIT + 1)
        else:
            tx["tip"] = "0x1"
        check((envelope.invoke_hash(tx) != envelope.invoke_hash(rows[0])) ==
              (case in ("amount", "tip")), ("bad mutation", case))
        check(host.run(tx) == [int.from_bytes(b"Account: invalid signature", "big")],
              ("bad validation accepted", case))
        check(not any(host.nonces.values()) and ledger(host.storage) == before,
              ("validation changed ledger", case))
        logs.append(host.log)
    host.finish()
    return logs


def without_gas(frame):
    caller, address, method, _, steps, out = frame
    return caller, address, method, steps, out


def run(host, rows, reference_receipts, final):
    host.begin()
    logs = []
    totals = Counter()
    for i, (tx, expected) in enumerate(zip(rows, reference_receipts, strict=True)):
        check(host.run(tx) is None, ("signature rejected", i))
        returns = [r for r in host.log if r[0] == "return"]
        entries = [r for r in host.log if r[0] == "enter"]
        check(returns[0][1] == "validate" and returns[0][2] == [VALID], "validation result")
        check(entries[0][5] == entries[1][5] == tx["calldata"], "signed calldata mismatch")
        # Nested calls finish in postorder. The old host has a different
        # gas schedule, so only compare its effects, steps and outputs.
        calls = {r[1]: tuple(hexes(r[2:5])) for r in entries}
        results = [(*calls[r[1]], r[5], r[2]) for r in returns[1:]]
        writes = [r[1:] for r in host.log if r[0] == "write"]
        check(results == list(map(without_gas, expected["results"])), ("call tree", i))
        check(writes == expected["writes"] and host.events == expected["events"], ("effects", i))
        totals.update(steps=sum(r[5] for r in returns), validation_steps=returns[0][5],
                      frames=len(returns), events=len(host.events), writes=len(writes))
        logs.append(host.log)
    stats = host.finish()
    check(stats["entries"] == 512 and stats["misses"] > 0 and stats["hits"] > 0, "inactive cache")
    if host.peer:
        check(512*112 <= stats["bytes"] <= 65536 and 0 <= stats["replacements"] < stats["misses"]
              and stats["misses"] - stats["replacements"] <= 512, "invalid Rust cache statistics")
    check(all(v == 1 for v in host.nonces.values()) and ledger(host.storage) == final,
          "final state mismatch")
    try:
        host.run(rows[0])
    except ValueError as exc:
        check(str(exc) == "nonce mismatch", "wrong replay failure")
    else:
        raise AssertionError("accepted duplicate transaction")
    totals.update(syscalls=sum(host.syscalls.values()))
    check(0 < host.validate_ns < host.ns, "invalid timing")
    return logs, totals, stats, [host.ns, host.validate_ns]


def benchmark(args):
    with ExitStack() as resources:
        market = resources.enter_context(closing(Market(args)))
        rows = prepare(market)
        expected, final = reference(market)
        peer = resources.enter_context(window.Peer(args.live))
        hosts = [resources.enter_context(closing(Host(market, args.constants, p))) for p in (None, peer)]
        if getattr(args, "native_clock", False):
            hosts[0].native_clock = window.NativeClock()
        bad_c, bad_rust = [controls(host, rows) for host in hosts]
        window.compare(bad_c, bad_rust, "invalid signatures")
        samples = []
        for i in range(args.samples + 1):
            # Warm both VMs once. Then alternate which engine goes first.
            order = hosts[::-1] if i % 2 == 0 else hosts
            pair = [run(host, rows, expected, final) for host in order]
            c, rust = pair[::-1] if i % 2 == 0 else pair
            for j, (a, b) in enumerate(zip(c[0], rust[0], strict=True)):
                window.compare(a, b, f"trader {j}")
            check(c[1] == rust[1], "work counts")
            observed = dict(journal=digest(c[0]), totals=c[1], c_cache=c[2], rust_cache=rust[2])
            if not i:
                evidence = observed
                continue
            check(evidence == observed, "nondeterministic receipt, work or cache")
            samples.append(c[3] + rust[3])
        report = dict(profile="signed-swaps/v1", traders=TRADERS, routes=8, hops=2,
                      clock="CLOCK_THREAD_CPUTIME_ID", cpu=args.cpu, unit="ns",
                      columns=["c_total", "c_validate", "rust_total", "rust_validate"],
                      samples=samples, median_ratio=statistics.median(r/c for c, _, r, _ in samples),
                      digests=dict(transactions=digest(rows), controls=digest(bad_c),
                                   initial=digest(ledger(market.state)), final=digest(final),
                                   classes=DIGEST, constants=archive.CONSTANTS,
                                   c=sha256((window.ROOT / "build/libcvm.so").read_bytes()).hexdigest(),
                                   rust=sha256(args.live.read_bytes()).hexdigest()),
                      flags=(window.ROOT / "build/.flags").read_text().splitlines(), **evidence)
        if getattr(args, "native_clock", False):
            hosts[0].native_clock.label(report)
        return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path)
    p.add_argument("openzeppelin", type=Path)
    p.add_argument("account", type=Path)
    p.add_argument("--constants", type=Path, required=True)
    p.add_argument("--live", type=Path, required=True)
    p.add_argument("--cpu", type=int, required=True)
    p.add_argument("--samples", type=int, default=6)
    p.add_argument("--native-clock", action="store_true",
                   help="diagnostic with both clocks inside the native runners")
    p.add_argument("--json", type=Path)
    p.set_defaults(traders=TRADERS)
    args = p.parse_args()
    if args.cpu not in os.sched_getaffinity(0) or not 1 <= args.samples <= 100:
        p.error("choose an allowed CPU and 1 to 100 samples")
    if args.json and os.path.lexists(args.json):
        p.error("choose a new JSON file")
    os.sched_setaffinity(0, {args.cpu})
    report = benchmark(args)
    if args.json:
        with args.json.open("x") as f:
            print(json.dumps(report, indent=2), file=f)
    print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
    main()
