"""Exercise two-hop swaps with nested calls and rollback over one evolving state."""
import argparse
import ctypes as c
import json
import os
import subprocess
from pathlib import Path
import statistics
import time

from frames import ROOT, check, checked, vm
from native import cache_clear, cache_free, cache_new, cache_stats
from routes import BUILTINS, OWNER, Chain, Revert, TxInfo, balance_slot

Felt, Word, Ptr = vm.Felt, vm.Word, vm.Ptr


class Entry(c.Structure):
    _fields_ = [("selector", Felt), ("pc", Word), ("count", Word), ("kinds", c.c_int * 8)]


class Contract(c.Structure):
    _fields_ = [("address", Felt), ("code", Ptr), ("hints", Ptr), ("length", Word),
                ("entries", c.POINTER(Entry)), ("count", Word)]


class Call(c.Structure):
    _fields_ = [("caller", Felt), ("address", Felt), ("selector", Felt),
                ("args", c.POINTER(Felt)), ("count", Word)]


class Slot(c.Structure):
    _fields_ = [("address", Felt), ("key", Felt), ("value", Felt)]


class Event(c.Structure):
    _fields_ = [("address", Felt), ("cells", Felt * 96), ("keys", Word), ("total", Word)]


class Context(c.Structure):
    _fields_ = [("sender", Felt), ("version", Felt), ("sender_version", Felt),
                ("hash", Felt), ("chain_id", Felt),
                ("nonce", Felt), ("signature", c.POINTER(Felt)), ("count", Word),
                ("witnesses", c.POINTER(Felt)), ("points", Word)]

    @classmethod
    def parse(cls, context, witnesses=None):
        *fields, signature = context
        sig = (Felt * len(signature))(*(felt(x) for x in signature))
        return cls(*(felt(v) for v in fields), sig, len(sig), witnesses,
                   len(witnesses)//2 if witnesses is not None else 0)


class Result(c.Structure):
    _fields_ = [("caller", Felt), ("address", Felt), ("selector", Felt),
                ("gas", Word), ("steps", Word), ("count", Word), ("data", c.POINTER(Felt))]


class Receipt(c.Structure):
    _fields_ = [("steps", Word), ("calls", Word), ("syscalls", Word), ("written", Word),
                ("emitted", Word), ("writes", c.POINTER(Slot)), ("events", c.POINTER(Event)),
                ("returned", Word), ("results", c.POINTER(Result))]


count_heap = os.environ.get("CVM_COUNT_HEAP") == "1"
variant = os.environ.get("CVM_ROUTE_BUILD", "default")
variants = {"default": "routes.so", "profile": "profile-routes.so", "training": "training.so",
            "capture": "capture-routes.so"}
if variant not in variants or (count_heap and variant != "default"):
    raise ValueError("invalid route build or incompatible heap instrumentation")
if variant == "profile":
    check((ROOT/"build/profile.flags").read_bytes() == (ROOT/"build/.flags").read_bytes(),
          "rebuild the profile with matching compiler flags")
library = "heap-routes.so" if count_heap else variants[variant]
lib = c.CDLL(str(ROOT / "build" / library))
if count_heap:
    heap_calls = lib.cvm_heap_calls
    heap_calls.restype, heap_calls.argtypes = Word, []


def bind(name, result, *args):
    api = getattr(lib, "route_" + name)
    api.restype, api.argtypes = result, args
    return api


create = bind("new", Ptr, c.POINTER(Contract), Word, c.POINTER(Slot), Word, Ptr, Ptr)
release = bind("free", None, Ptr)
rewind = bind("rewind", None, Ptr)
context = bind("context", None, Ptr, c.POINTER(Context))
execute = bind("execute", c.c_int, Ptr, c.POINTER(Call), Word, c.POINTER(Receipt))
use_curve = bind("curve", None, Ptr, Ptr, Ptr)
use_gas = bind("gas", None, Ptr, Word)
failure = bind("failure", c.POINTER(Felt), Ptr, c.POINTER(Word))
lookup = bind("read", c.c_int, Ptr, c.POINTER(Slot))
cache_components = vm.bind("cache_components", c.c_int, Ptr, Word)
component_hits = vm.bind("cache_component_hits", None, Ptr, c.POINTER(Word), c.POINTER(Word))


def felt(x):
    return Felt.parse(str(x))


def entries(image):
    items = []
    for selector, e in image.entries.items():
        if any(b not in BUILTINS for b in e["builtins"]):
            continue
        tags = [BUILTINS[b][0] for b in e["builtins"]]
        items.append(Entry(felt(selector), e["offset"], len(tags), (c.c_int * 8)(*tags)))
    return (Entry * len(items))(*items)


def transaction(calls):
    out = []
    for caller, address, selector, args in calls:
        values = (Felt * len(args))(*(felt(x) for x in args))
        out.append(Call(felt(caller), felt(address), felt(selector), values, len(args)))
    return (Call * len(out))(*out)


class Native:
    def __init__(self, chain, cache=False, *, cache_entries=1024):
        contracts = []
        for addr, image in chain.images.items():
            items = entries(image)
            contracts.append(Contract(felt(addr), image.program, image.hints,
                                      image.length, items, len(items)))
        slots = [Slot(felt(a), felt(k), felt(x)) for a, state in chain.state.items()
                 for k, x in state.items() if x]
        self.contracts = (Contract * len(contracts))(*contracts)
        self.cache = cache_new(cache_entries) if cache else None
        check(not cache or self.cache, "cache")
        try:
            self.r = create(self.contracts, len(contracts), (Slot * len(slots))(*slots),
                            len(slots), chain.table, self.cache)
            check(self.r, "route setup")
        except BaseException:
            cache_free(self.cache)
            raise
        self.output = Receipt()
        self.metadata = None

    def set_context(self, data, witnesses=None):
        metadata = Context.parse(data, witnesses) if data else None
        context(self.r, metadata)
        self.metadata = metadata

    def close(self):
        release(self.r)
        cache_free(self.cache)

    def read(self, addr, key):
        slot = Slot(felt(addr), felt(key), Felt())
        checked(lookup(self.r, c.byref(slot)))
        return int(slot.value)

    def verify(self, calls, expected):
        current = transaction(calls)
        rc = execute(self.r, current, len(current), c.byref(self.output))
        r = self.output
        if expected is None:
            check(vm.error(rc) == b"assertion_failed" and not (r.written or r.emitted or r.returned),
                  ("rollback", vm.error(rc), r.calls, r.steps))
            return
        checked(rc)
        observed = self.receipt()
        for name, value in observed.items():
            check(value == expected[name], ("native", name))
        final = {(a, k): v for a, k, v in observed["writes"]}
        for (a, k), v in final.items():
            check(self.read(a, k) == v, "storage value")

    def receipt(self):
        r = self.output
        writes = [(int(s.address), int(s.key), int(s.value)) for s in r.writes[:r.written]]
        events = [(int(e.address), list(map(int, e.cells[:e.keys])),
                   list(map(int, e.cells[e.keys:e.total]))) for e in r.events[:r.emitted]]
        results = [(int(x.caller), int(x.address), int(x.selector), x.gas, x.steps,
                    list(map(int, x.data[:x.count]))) for x in r.results[:r.returned]]
        return dict(steps=r.steps, calls=r.calls, syscalls=r.syscalls,
                    writes=writes, events=events, results=results)

    def check_missing_selector(self, tx):
        # Exercise failure after a committed ERC20 transfer. Its debit and
        # credit, writes, event and return must disappear as one transaction.
        caller, asset, _, args = tx[0]
        touched = [balance_slot(a) for a in (caller, args[0])]
        before = [self.read(asset, k) for k in touched]
        unknown = (caller, tx[1][1], 0, [])
        calls = transaction([tx[0], unknown])
        rc = execute(self.r, calls, len(calls), c.byref(self.output))
        r = self.output
        check(vm.error(rc) == b"missing_cell" and r.calls == 1 and r.steps > 0,
              ("unknown selector", vm.error(rc)))
        check(not (r.written or r.emitted or r.returned), "leaked receipt")
        check([self.read(asset, k) for k in touched] == before, "leaked token transfer")

    def sample(self, calls, samples, cold, *, audit=None):
        batch = [transaction(tx) for tx in calls]
        contexts = ([Context.parse(TxInfo(tx[0][1])) for tx in calls]
                    if self.metadata is not None else [])
        output = c.byref(self.output)
        measurements = dict(wall_ns=[], process_ns=[])
        for _ in range(samples):
            rewind(self.r)
            begin = time.perf_counter_ns()
            cpu = time.process_time_ns()
            if cold:
                cache_clear(self.cache)
            for i, tx in enumerate(batch):
                if contexts:
                    context(self.r, contexts[i])
                if execute(self.r, tx, len(tx), output):
                    raise ValueError("trade failed during measurement")
            measurements["process_ns"].append(time.process_time_ns() - cpu)
            measurements["wall_ns"].append(time.perf_counter_ns() - begin)
            if audit:
                audit(self, cold)
        if contexts:
            context(self.r, self.metadata)
        return measurements

    def stats(self):
        hits, misses = Word(), Word()
        cache_stats(self.cache, c.byref(hits), c.byref(misses))
        return hits.value, misses.value

    def components(self):
        left, right = Word(), Word()
        component_hits(self.cache, c.byref(left), c.byref(right))
        return left.value, right.value


def check_transactions(chain, hosts, initial):
    # Opposite directions use overlapping pool state. The malformed second
    # hop must leave no transfer, first-hop writes or events behind.
    for host in hosts:
        host.check_missing_selector(chain.transaction(0, 1))
    if chain.account:
        _, user, method, args = chain.envelope(chain.transaction(0, 1))[0]
        unauthorized = OWNER, user, method, args
        chain.context = TxInfo(user)
        try:
            chain.invoke(*unauthorized)
        except Revert as e:
            check(e.args[1] == [b"Account: invalid caller"], e)
        else:
            raise AssertionError("nonzero account caller succeeded")
        check(chain.state == initial, "unauthorized state change")
        for host in hosts:
            host.set_context(chain.context)
            host.verify([unauthorized], None)
        print("account caller check passed", flush=True)
    for kind in ("opposite", "mixed"):
        chain.state = {a: values.copy() for a, values in initial.items()}
        for host in hosts:
            rewind(host.r)
        for i in range(2 if kind == "opposite" else 8):
            invalid = kind == "mixed" and i == 2
            tx = chain.transaction(i, 1 if kind == "opposite" else 2,
                                   reverse=kind == "opposite" and i == 1, invalid=invalid)
            expected = chain.execute(tx, invalid)
            for host in hosts:
                if chain.context:
                    host.set_context(chain.context, chain.witnesses)
                host.verify(chain.envelope(tx), expected)
                if invalid:
                    for a, k in chain.rolled_back:
                        check(host.read(a, k) == chain.state[a].get(k, 0), "leaked state after rollback")
        print(kind, "calls passed", flush=True)


def interleaved(binary, request, peers):
    """Rotate warm processes on one CPU. Synchronization is outside both clocks."""
    request["interleave"] = True
    request["park"] = True
    check("Rust" in peers and request["samples"] > 0, "empty interleaving")
    with subprocess.Popen([binary], text=True, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as child:
        try:
            child.stdin.write(json.dumps(request) + "\n")
            child.stdin.flush()
            order = list(peers)
            for i in range(request["samples"]):
                check(child.stdout.readline().strip() == f"ready {i}", "Rust peer not ready")
                for label in order:
                    if label == "Rust":
                        child.stdin.write(f"go {i}\n")
                        child.stdin.flush()
                        status = "parked" if i+1 == request["samples"] else "done"
                        check(child.stdout.readline().strip() == f"{status} {i}",
                              "Rust peer did not finish or needs rebuilding")
                    else:
                        peers[label]()
                order = order[1:] + order[:1]
            child.stdin.write("release\n")
            child.stdin.close()
            result = json.loads(child.stdout.readline())
            check(not child.stdout.read().strip() and child.wait() == 0, "unexpected Rust output")
            return result
        except BaseException:
            child.kill()
            raise


def rust_run(binary, chain, initial, trades, samples, *, context_data=None, contexts=None,
             warmup=None, peers=None, gas=None):
    images = list(dict.fromkeys(chain.images.values()))
    classes = []
    for image in images:
        words = [str(int(x, 16)) for x in image.casm["bytecode"]]
        words.append(str(0x208B7FFF7FFF7FFE))
        classes.append(dict(program=words, hints=image.casm["hints"],
                            entries=[[str(k), e["offset"], e["builtins"]]
                                     for k, e in image.entries.items()
                                     if all(b in BUILTINS for b in e["builtins"])]))
    addresses = [[str(a), images.index(image)] for a, image in chain.images.items()]
    state = [[str(a), str(k), str(v)] for a, data in initial.items()
             for k, v in data.items() if v]
    if warmup is not None:
        trades = [warmup, *trades]
    transactions = [[[str(a), str(b), str(c), list(map(str, d))] for a, b, c, d in tx]
                    for tx in trades]
    request = dict(classes=classes, addresses=addresses, state=state, account=bool(chain.account),
                   transactions=transactions, samples=samples)
    if context_data is not None:
        request["signed"] = context_data
    if contexts is not None:
        request["contexts"] = contexts
    if gas is not None:
        request["gas"] = gas
    if warmup is not None:
        request["measure_first"] = True
    if peers is None:
        raw = subprocess.check_output([binary], input=json.dumps(request) + "\n",
                                      text=True, timeout=900)
        result = json.loads(raw)
    else:
        result = interleaved(binary, request, peers)
    if context_data is not None:
        chain.check_rust(result)
    check(len(result["times"]) == samples, "Rust batch timing count")
    return result


def compare_receipts(result, receipts):
    for index, (got, want) in enumerate(zip(result["receipts"], receipts, strict=True)):
        check("panic" not in got, ("unexpected Rust panic", index))
        got["writes"] = [tuple(map(int, row)) for row in got["writes"]]
        got["events"] = [(int(a), list(map(int, k)), list(map(int, d)))
                         for a, k, d in got["events"]]
        got["results"] = [(int(a), int(b), int(s), int(g), n, list(map(int, result)))
                          for a, b, s, g, n, result in got["results"]]
        for k in ("steps", "calls", "syscalls", "writes", "events", "results"):
            check(got[k] == want[k], ("Rust", index, k))
    print(result["peer"]["engine"], result["peer"]["loop"],
          "matched counts, per-call returns, gas, writes and events", flush=True)

    def column(i):
        return [r[i] for r in result["times"]]

    return dict(Rust=dict(wall_ns=column(0), process_ns=column(1)),
                Rust_with_load=dict(wall_ns=column(2), process_ns=column(3)))


def rust_compare(binary, chain, initial, trades, receipts, samples, *, context_data=None):
    result = rust_run(binary, chain, initial, trades, samples, context_data=context_data)
    return compare_receipts(result, receipts)


def paired(args, report, chain, initial, trades, receipts, plain, repeat, fresh, audit):
    peers = {"Rust": None}

    def install(label, host, clear):
        row = report[label] = dict(wall_ns=[], process_ns=[])
        def sample():
            for name, values in host.sample(trades, 1, clear, audit=audit).items():
                row[name].extend(values)
        peers[label] = sample

    install("C", plain, False)
    install("C_repeat", repeat, False)
    for label, host in fresh:
        install(label, host, True)
    report["rotating_order"] = list(peers)
    result = rust_run(args.live, chain, initial, trades, args.samples, peers=peers)
    report.update(peer=result["peer"], reuse_stats=result["reuse_stats"])
    report.update(compare_receipts(result, receipts))
    for label in list(peers)[1:]:
        ratios = [rust / cand for rust, cand in
                  zip(report["Rust"]["wall_ns"], report[label]["wall_ns"], strict=True)]
        print(label, "paired wall median Rust/C", round(statistics.median(ratios), 3),
              "wins", sum(r > 1 for r in ratios), "/", len(ratios), flush=True)


def run(chain, hosts, args):
    initial = chain.snapshot()
    check_transactions(chain, hosts, initial)
    for routes in args.routes:
        chain.state = {a: v.copy() for a, v in initial.items()}
        for host in hosts:
            rewind(host.r)
        plain, memo = hosts[:2]
        for host in hosts[1:]:
            cache_clear(host.cache)
        trades = [chain.transaction(i, routes, reverse=args.alternate and (i // routes) % 2)
                  for i in range(args.traders)]
        payments = []
        receipts = []
        totals = dict(steps=0, calls=0, syscalls=0, writes=0, events=0)
        for tx in trades:
            expected = chain.execute(tx)
            for host in hosts:
                if chain.context:
                    host.set_context(chain.context, chain.witnesses)
                host.verify(chain.envelope(tx), expected)
            receipts.append(expected)
            payments.append(expected["payment"])
            for k in totals:
                totals[k] += len(expected[k]) if isinstance(expected[k], list) else expected[k]
        if not args.alternate:
            for i in range(routes, len(trades)):
                check(payments[i] < payments[i-routes], "missing pool progression")
        trades = [chain.envelope(tx) for tx in trades]
        print(routes, "routes", totals, "first/last receipts", payments[0], payments[-1],
              "cache hits/misses", memo.stats(), flush=True)
        report = dict(totals, payments=payments, first_batch_cache=memo.stats(),
                      cache_entries=args.cache_entries, traders=args.traders,
                      alternate=args.alternate, account=bool(args.account))
        fresh = [("C_fresh", memo)]
        if args.component_cache:
            parts = hosts[2]
            check(parts.stats() == memo.stats(), "different pair-cache hit counts")
            print("component cache left/right hits", parts.components(), flush=True)
            report.update(component_entries_per_side=args.component_cache,
                          first_batch_component_hits=parts.components())
            fresh.append(("C_components_fresh", parts))
        if count_heap:
            for host in hosts:
                host.sample(trades, 1, False)
                before = heap_calls()
                check(before > 0, "linker did not instrument route setup")
                host.sample(trades, 2, bool(host.cache))
                check(before == heap_calls(), "a warmed C route changed heap ownership")
            print("zero linked C heap calls in two further batches per host", flush=True)
        final = {(a, k): value for receipt in receipts for a, k, value in receipt["writes"]}

        def audit(host, cold):
            for field, value in host.receipt().items():
                check(value == receipts[-1][field], ("timed last receipt", field))
            for (addr, key), value in final.items():
                check(host.read(addr, key) == value, ("timed final storage", addr, key))
            if cold:
                check(host.stats() == report["first_batch_cache"], "fresh pair-cache counts")
                if args.component_cache and host is parts:
                    check(host.components() == report["first_batch_component_hits"],
                          "fresh component-cache counts")

        if args.interleave:
            repeat = hosts[-1]
            check(repeat.stats() == memo.stats(), "different pair-cache warmups")
            paired(args, report, chain, initial, trades, receipts, plain, repeat, fresh, audit)
        elif not args.c_only:
            result = rust_run(args.live, chain, initial, trades, args.samples)
            report.update(peer=result["peer"], reuse_stats=result["reuse_stats"])
            report.update(compare_receipts(result, receipts))
        if args.samples and not args.interleave:
            report["C"] = plain.sample(trades, args.samples, False, audit=audit)
            report["C_repeat"] = memo.sample(trades, args.samples, False, audit=audit)
            for label, _ in fresh:
                report[label] = dict(wall_ns=[], process_ns=[])
            for _ in range(args.samples):
                for label, host in fresh:
                    for k, v in host.sample(trades, 1, True, audit=audit).items():
                        report[label][k].extend(v)
                fresh.reverse()  # alternate the first measured fresh-cache arm
        if args.samples:
            for label, result in report.items():
                if isinstance(result, dict) and "wall_ns" in result:
                    print(label, "median batch ms",
                          {k.removesuffix("_ns"): round(statistics.median(v)/1e6, 3)
                           for k, v in result.items()}, flush=True)
        yield routes, report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path)
    p.add_argument("openzeppelin", type=Path)
    p.add_argument("--samples", type=int, default=0)
    p.add_argument("--cache-entries", type=int, default=1024, metavar="N",
                   help="power-of-two capacity of the Pedersen pair caches")
    p.add_argument("--component-cache", type=int, default=0, metavar="N",
                   help="also time fresh Pedersen component caches of N entries per side")
    p.add_argument("--account", type=Path, help="wrap each trade in OZ AccountUpgradeable __execute__")
    p.add_argument("--routes", type=int, nargs="+", choices=(1, 8), default=[8, 1])
    p.add_argument("--json", type=Path)
    target = Path(os.environ.get("CARGO_TARGET_DIR", ROOT / "bench/rust/target"))
    p.add_argument("--live", type=Path, default=target / "release/live")
    p.add_argument("--c-only", action="store_true")
    p.add_argument("--interleave", action="store_true",
                   help="rotate C and Rust per sample, check each timed final state")
    p.add_argument("--traders", type=int, default=32, choices=range(1, 129), metavar="N")
    p.add_argument("--alternate", action="store_true",
                   help="reverse each route on alternating visits")
    args = p.parse_args()
    if args.interleave and (args.samples < 1 or args.c_only):
        p.error("interleaving requires Rust and positive --samples")
    if count_heap and args.samples:
        p.error("run allocation checks separately from timings")
    if args.samples < 0:
        p.error("nonnegative sample count required")
    for n in [args.cache_entries, args.component_cache or 1]:
        if not 0 < n <= vm.MAX_WORD or n & (n - 1):
            p.error("cache capacities must be positive powers of two")
    chain = Chain(args)
    hosts = []
    try:
        chain.setup()
        print("setup", chain.steps, "steps,", chain.calls, "frames", flush=True)
        hosts.append(Native(chain))
        hosts.append(Native(chain, True, cache_entries=args.cache_entries))
        if args.component_cache:
            hosts.append(Native(chain, True, cache_entries=args.cache_entries))
            checked(cache_components(hosts[-1].cache, args.component_cache))
        if args.interleave:
            # Keep the repeat arm warm independently of fresh-arm clears.
            hosts.append(Native(chain, True, cache_entries=args.cache_entries))
        report = dict(run(chain, hosts, args))
        if args.json:
            args.json.write_text(json.dumps(report, indent=2) + "\n")
    finally:
        for host in hosts:
            host.close()
        chain.close()


if __name__ == "__main__":
    main()
