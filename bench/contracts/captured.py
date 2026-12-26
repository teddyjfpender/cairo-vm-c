"""Run the three stages of a signed mainnet transfer with Python and C hosts."""
import argparse
from collections import Counter
import ctypes as c
import json
from pathlib import Path
import statistics
import time

from envelope import CHAIN, STRK, verify
from frames import GAS, check, hexes, read_archive, update, vm, walk
from native import bases_free, bases_new, curve_free, curve_new
from routes import Chain, Image, Revert, TxInfo, new_table, selector
from trades import Native, bind, execute, felt, rewind, rust_compare, transaction, use_curve

failure = bind("failure", c.POINTER(vm.Felt), vm.Ptr, c.POINTER(vm.Word))

# Public test witness from CairoVM/Builtins/EcOp.lean. The entry point
# executes RandomEcPoint in a loop. Supply a bounded pool for this input.
PRESET = (0x68CAA9509B7C2E90B4D92661CBF7C465471C1E8598C5F989691EEF6653E0F38,
          0x79A8673F498531002FC549E06FF2010FFC0C191CCEB7DA5532ACB95CDCB591)
# Pinned 0.14.4 v1_bound_accounts_cairo1 includes this Argent class.
ARGENT = 0x1A736D6ED154502257F02B1CCDF4D9D1089F80811CD6ACAD48E6B6A9D1F2003
MAX_V1_TIP = 0x746A5288000
STAGES = ("validate", "execute", "fee_transfer")


def call_args(call):
    fields = ("caller_address", "contract_address", "entry_point_selector")
    return (*hexes(call[k] for k in fields), hexes(call["calldata"]))


def returns(call):
    for child in call["calls"]:
        yield from returns(child)
    yield call_args(call)[:3] + (hexes(call["result"]),)


def events(stage):
    ordered = [(e["order"], int(call["contract_address"], 16), hexes(e["keys"]), hexes(e["data"]))
               for call in walk(stage) for e in call["events"]]
    return [(a, k, v) for _, a, k, v in sorted(ordered)]


class Capture(Chain):
    account = None  # No synthetic OpenZeppelin account context.

    def __init__(self, path):
        capture = read_archive(path, "execution")
        selected = read_archive(path, "modern")["20061000.json"]
        block = selected["block"]
        record = block["transactions"][0]
        tx, receipt = record["transaction"], record["receipt"]
        tx_hash, self.fee = verify(selected, 0)
        check(receipt["execution_status"] == "SUCCEEDED", "expected a successful transaction")
        self.expected_events = [(int(e["from_address"], 16), hexes(e["keys"]), hexes(e["data"]))
                                for e in receipt["events"]]
        self.root = selected["traces"][0]["trace_root"]
        self.stages = [self.root[name + "_invocation"] for name in STAGES]
        sender = int(tx["sender_address"], 16)
        nonce, version = hexes([tx["nonce"], tx["version"]])
        check(version == 3 and int(tx["tip"], 16) <= MAX_V1_TIP, "v1-bound account rule")
        self.context = TxInfo(sender, version, 1, tx_hash, CHAIN, nonce, tuple(hexes(tx["signature"])))
        self.witnesses = (vm.Felt * 16)(*(felt(x) for x in PRESET * 8))
        args = hexes(tx["calldata"])
        self.sequencer = int(block["sequencer_address"], 16)
        payment = [self.sequencer, self.fee, 0]
        self.calls_in = [(0, sender, selector("__validate__"), args),
                         (0, sender, selector("__execute__"), args),
                         (sender, STRK, selector("transfer"), payment)]
        check(self.calls_in == list(map(call_args, self.stages)), "top-level call mismatch")
        hashes = {int(a, 16): h for kind, a, _, h in capture["reads"] if kind == "H"}
        nonces = {int(a, 16): int(n, 16) for kind, a, _, n in capture["reads"] if kind == "N"}
        check(int(hashes[sender], 16) == ARGENT, "unexpected account class")
        check(nonces[sender] == nonce, "prestate nonce")
        self.nonce = nonce
        self.images = {}
        self.table = new_table()
        check(self.table, "table")
        # This account's calldata is two transfer calls, each encoded as
        # [token, selector, 3, recipient, low, high].
        check(len(args) == 13 and args[0] == 2, "account calldata")
        targets = {sender, STRK}
        for offset in (1, 7):
            token, method, size = args[offset:offset+3]
            check(method == selector("transfer") and size == 3, "token calldata")
            targets.add(token)
        for address in sorted(targets):
            self.images[address] = Image.from_archive(capture["classes"][hashes[address]]["class"])
        self.state = {addr: {} for addr in self.images}
        for kind, a, k, v in capture["reads"]:
            if kind == "S" and int(a, 16) in self.images:
                self.state[int(a, 16)][int(k, 16)] = int(v, 16)
        self.initial = self.snapshot()

    def invoke(self, sender, addr, method, args, gas=GAS):
        self.entered.append((sender, addr, method, args))
        return super().invoke(sender, addr, method, args, gas)

    def apply(self, stage):
        self.steps = self.calls = 0
        self.syscalls = Counter()
        self.events, self.writes, self.results, self.entered = [], [], [], []
        self.invoke(*self.calls_in[self.stages.index(stage)])
        check(self.entered == list(map(call_args, walk(stage))), "captured nested calldata")
        check([(a, b, c, output) for a, b, c, _, _, output in self.results]
              == list(returns(stage)), "captured call tree and results")
        check(self.events == events(stage), "captured events")
        return dict(steps=self.steps, calls=self.calls, syscalls=sum(self.syscalls.values()),
                    events=self.events, writes=self.writes, results=self.results)

    def reject(self, host, context, message):
        original = self.context
        self.context = context
        host.set_context(context, self.witnesses)
        try:
            self.apply(self.stages[0])
        except Revert as e:
            check(e.args[1] == [message], e)
        else:
            raise AssertionError("invalid validation context accepted")
        finally:
            self.context = original
        check(self.state == self.initial and not self.events and not self.writes, "validation effects")
        host.verify([self.calls_in[0]], None)
        count = vm.Word()
        panic = failure(host.r, c.byref(count))
        words = [int.from_bytes(message, "big")]
        check(count.value == 1 and int(panic[0]) == words[0], "native validation panic")
        check(host.output.steps == self.steps, "native rejection step count")
        self.controls.append(dict(steps=self.steps, output=list(map(str, words))))

    def record(self, frame):
        steps = self.results[-1][4]
        rows = [frame.trace[i].row() for i in range(steps)] + [vm.regs(frame.v).row()]
        data = [[vm.read(frame.v, vm.Addr(s, i)).export() for i in range(vm.size(frame.v, s))]
                for s in range(1, frame.host.next_segment)]
        self.captures.append(dict(registers=rows, data=data))

    def check_rust(self, result):
        check(result["controls"] == self.controls, "Rust validation panics and steps")
        for i, (got, want) in enumerate(zip(result["captures"], self.captures, strict=True)):
            check(got["registers"] == want["registers"], ("Rust frame register trace", i))
            for s, (a, b) in enumerate(zip(got["data"], want["data"], strict=True), 1):
                if a != b:
                    for offset, (x, y) in enumerate(zip(a, b)):
                        check(x == y, ("Rust frame cell", i, s, offset, x, y))
                    raise ValueError(("Rust segment size", i, s, len(a), len(b)))
        print("Rust v4 matched all validation panics, frame register traces and data segments")

    def compare(self, binary, samples):
        meta = self.context
        signed = {k: str(v) for k, v in meta._asdict().items() if k != "signature"}
        signed["signature"] = list(map(str, meta.signature))
        signed["points"] = [[str(int(x)), str(int(y))]
                            for x, y in zip(self.witnesses[::2], self.witnesses[1::2])]
        return rust_compare(binary, self, self.initial, [[call] for call in self.calls_in],
                            self.receipts, samples, context_data=signed)

    def run(self, host):
        meta = self.context
        self.controls, self.receipts, self.captures = [], [], []
        self.reject(host, meta._replace(signature=()), b"argent/invalid-signature-length")
        self.reject(host, meta._replace(tx_hash=meta.tx_hash + 1), b"argent/invalid-owner-sig")
        self.reject(host, meta._replace(sender_version=3), b"argent/invalid-tx-version")
        print("missing signature, mismatched transaction hash and wrong version rejected")

        host.set_context(meta, self.witnesses)
        for name, call, stage in zip(STAGES, self.calls_in, self.stages, strict=True):
            if name == "fee_transfer":
                payer = self.balance(STRK, meta.sender)
                recipient = self.balance(STRK, self.sequencer)
            result = self.apply(stage)
            host.verify([call], result)
            self.receipts.append(result)
            if name == "validate":
                check(not self.writes and not self.events, "validation effects")
                check(self.results[-1][-1] == [int.from_bytes(b"VALID", "big")], "account validation")
                self.nonce += 1
            if name == "fee_transfer":
                check(self.balance(STRK, meta.sender) == payer - self.fee, "STRK fee debit")
                check(self.balance(STRK, self.sequencer) == recipient + self.fee, "STRK fee credit")
            print(name, dict(steps=self.steps, calls=self.calls, events=len(self.events)))

        check([e for r in self.receipts for e in r["events"]] == self.expected_events,
              "ordered receipt events")
        print("recomputed Invoke v3 hash and matched STRK fee debit and credit of", self.fee, "FRI")
        diff = self.root["state_diff"]
        expected = {}
        update(diff, expected)
        changed = {(a, k): v for a, state in self.state.items() for k, v in state.items()
                   if self.initial[a].get(k, 0) != v}
        check(expected == changed, "captured storage diff")
        for (a, k), value in expected.items():
            check(host.read(a, k) == value, "native storage diff")
        check(diff["nonces"] == [dict(contract_address=hex(meta.sender), nonce=hex(self.nonce))],
              "captured nonce")
        print("matched all frame returns, events,", len(changed), "changed storage keys and nonce")


def measure(host, chain, samples):
    calls = [transaction([call]) for call in chain.calls_in]
    final = {(a, k): v for receipt in chain.receipts for a, k, v in receipt["writes"]}
    result = dict(wall_ns=[], process_ns=[])
    output = c.byref(host.output)
    for _ in range(samples):
        rewind(host.r)
        wall = time.perf_counter_ns()
        cpu = time.process_time_ns()
        for call in calls:
            if execute(host.r, call, 1, output):
                raise ValueError("signed call failed during timing")
        result["process_ns"].append(time.process_time_ns() - cpu)
        result["wall_ns"].append(time.perf_counter_ns() - wall)
        check(host.receipt() == chain.receipts[-1], "timed fee-transfer receipt")
        for (a, k), value in final.items():
            check(host.read(a, k) == value, ("timed signed storage", a, k))
    rewind(host.r)
    for call, receipt in zip(chain.calls_in, chain.receipts, strict=True):
        host.verify([call], receipt)
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path)
    p.add_argument("--live", type=Path, help="also compare the Rust v4 live executable")
    p.add_argument("--samples", type=int, default=0)
    p.add_argument("--json", type=Path)
    p.add_argument("--curve", action="store_true", help="use the EC_OP and square root tables")
    args = p.parse_args()
    if args.samples < 0 or (args.samples and not args.live):
        p.error("timed comparisons require --live and a positive sample count")
    chain = Capture(args.fixtures)
    curve = curve_new() if args.curve else None
    bases = bases_new(8) if args.curve else None
    check(not args.curve or curve and bases, "curve tables")
    try:
        host = Native(chain)
        use_curve(host.r, curve, bases)
        try:
            if args.live:
                chain.trace = True
                chain.observe = chain.record
            chain.run(host)
            report = {}
            if args.live:
                report = chain.compare(args.live, args.samples)
            if args.samples:
                report["C"] = measure(host, chain, args.samples)
                for name, times in report.items():
                    print(name, "median microseconds",
                          {k.removesuffix("_ns"): round(statistics.median(v)/1000, 2)
                           for k, v in times.items()})
            if args.json:
                report["transaction_hash"] = hex(chain.context.tx_hash)
                report["fee_fri"] = str(chain.fee)
                report["stages"] = [{k: r[k] for k in ("steps", "calls", "syscalls")}
                                    for r in chain.receipts]
                args.json.write_text(json.dumps(report, indent=2) + "\n")
        finally:
            host.close()
    finally:
        chain.close()
        curve_free(curve)
        bases_free(bases)


if __name__ == "__main__":
    main()
