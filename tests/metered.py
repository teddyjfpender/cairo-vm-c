"""Exercise ABI 1 on the independent, digest-pinned #238 linked cases."""
import argparse
import ctypes as c
from hashlib import sha256
import importlib.util
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import casm
from vm import Addr, Felt, Ptr, Regs, Word, bind, error, read, size


class Entry(c.Structure):
    _fields_ = [("selector", Felt), ("kind", Word), ("pc", Word), ("count", Word),
                ("builtins", c.c_int * 12)]


class Limits(c.Structure):
    _fields_ = [(k, Word) for k in "segments stack cells calldata steps writes events pairs keys accesses gates flags".split()]


class Slot(c.Structure):
    _fields_ = [("key", Felt), ("value", Felt)]


class Span(c.Structure):
    _fields_ = [("begin", Addr), ("end", Addr)]


class Event(c.Structure):
    _fields_ = [("keys", Span), ("data", Span)]


class Request(c.Structure):
    _fields_ = [("caller", Felt), ("contract", Felt), ("gas", Word), ("steps", Word),
                ("args", c.POINTER(Felt)), ("count", Word), ("state", c.POINTER(Slot)),
                ("slots", Word), ("points", c.POINTER(Felt)), ("pairs", Word)]


class Receipt(c.Structure):
    _fields_ = [("steps", Word), ("syscalls", Word), ("gas", Word), ("panic", c.c_int),
                ("result", Span), ("writes", c.POINTER(Slot)), ("written", Word),
                ("events", c.POINTER(Event)), ("emitted", Word)]


class Witness(c.Structure):
    _fields_ = [("vm", Ptr), ("trace", c.POINTER(Regs)), ("rows", Word), ("segments", Word),
                ("steps", Word), ("final", Regs), ("error", c.c_int), ("panic", c.c_int)]


Sink = c.CFUNCTYPE(c.c_int, Ptr, c.POINTER(Witness))
create = bind("engine_create", c.c_int, Word, Word, c.POINTER(Ptr))
destroy = bind("engine_destroy", None, Ptr)
compile_class = bind("class_compile", c.c_int, Ptr, c.POINTER(Felt), Word, c.POINTER(casm.Hint),
                     Word, c.POINTER(Entry), Word, c.POINTER(Ptr))
release = bind("class_destroy", None, Ptr)
worker = bind("worker_create", c.c_int, Ptr, Word, c.POINTER(Felt), Word, c.POINTER(Limits), c.POINTER(Ptr))
free = bind("worker_destroy", None, Ptr)
call = bind("execute_call", c.c_int, Ptr, c.POINTER(Request), c.POINTER(Receipt))
export = bind("witness_export", c.c_int, Ptr, Sink, Ptr)
KINDS = {"EXTERNAL": 1, "CONSTRUCTOR": 2, "L1_HANDLER": 3}
PORTS = dict(range_check=2, range_check96=3, bitwise=4, pedersen=5, poseidon=6,
             ec_op=7, keccak=8, segment_arena=9, add_mod=11, mul_mod=12)
LINKED = "2b58f65074a4b209637001f2aa08d5796bd38ac98c9c56003ebf2bdc8fe2e643"


def check(ok, why):
    if not ok:
        raise ValueError(why)


def felt(n):
    return Felt.parse(str(n))


def words(nums):
    return (Felt * len(nums))(*map(felt, nums))


def image(engine, raw):
    entries = []
    for kind, rows in raw["entry_points_by_type"].items():
        for row in rows:
            builtins = [PORTS[x] for x in row["builtins"]]
            entries.append(Entry(felt(int(row["selector"], 0)), KINDS[kind], row["offset"],
                                 len(builtins), (c.c_int * 12)(*builtins)))
    code = words([int(x, 0) for x in raw["bytecode"]])
    hints = [casm.translate(pc, x) for pc, group in raw["hints"] for x in group]
    handle = Ptr()
    rc = compile_class(engine, code, len(code), (casm.Hint * len(hints))(*hints), len(hints),
                       (Entry * len(entries))(*entries), len(entries), c.byref(handle))
    check(rc == 0, ("compile", error(rc)))
    return handle


def cell(vm, at, i=0):
    x = read(vm, Addr(at.seg, at.off+i))
    check(x.kind in (1, 2), ("hole", at.seg, at.off+i))
    return int(x.v.f) if x.kind == 1 else x.v.p


def span(vm, start, end):
    check(start.seg == end.seg and start.off <= end.off <= size(vm, end.seg), "invalid span")
    return [cell(vm, start, i) for i in range(end.off - start.off)]


def journal(vm, index, req):
    """Decode actual request/response memory, including provisional effects."""
    ops, cursor = [], 0
    while cursor < size(vm, index):
        def get(i):
            return cell(vm, Addr(index, cursor), i)
        name = get(0).to_bytes(32, "big").lstrip(b"\0").decode()
        gas = get(1)
        width, price = {"StorageRead": (4, 5000), "StorageWrite": (5, 5000),
                        "GetExecutionInfo": (2, 1000), "EmitEvent": (6, 1000),
                        "LibraryCall": (6, 61000)}[name]
        row = dict(tag=name, gas=gas, words=[], keys=[], data=[])
        low = gas < price
        fail = low or name == "LibraryCall"
        check(get(width) == (gas if low else gas-price) and get(width+1) == int(fail),
              ("wrong response gas/tag", cursor))
        if name.startswith("Storage"):
            check(get(2) == 0, "storage domain")
            row["words"] = [get(i) for i in range(3, width)]
            if low:
                row["tag"] += "Failure"
            elif name == "StorageRead":
                row["words"].append(get(width+2))
        if name == "LibraryCall":
            row.update(words=[get(2), get(3)], data=span(vm, get(4), get(5)))
        if name == "EmitEvent":
            row.update(keys=span(vm, get(2), get(3)), data=span(vm, get(4), get(5)))
        if fail:
            message = b"Syscall out of gas" if low else b"CLASS_HASH_NOT_DECLARED"
            check(span(vm, get(width+2), get(width+3)) == [int.from_bytes(message, "big")],
                  "wrong failure span")
        elif name == "GetExecutionInfo":
            info = get(width+2)
            check([cell(vm, info, i) for i in (2, 3, 4)] ==
                  [req["caller"], req["owner"], req["selector"]], "wrong context")
        ops.append(row)
        cursor += width + (4 if fail else 3 if name in ("StorageRead", "GetExecutionInfo") else 2)
    check(cursor == size(vm, index), "trailing system words")
    return ops


def observe(w, out, req, ports, trace):
    vm = w.vm
    check(not w.error and w.steps == out.steps and w.panic == out.panic, "bad witness")
    if trace:
        check(w.rows == out.steps and w.trace[0].pc.off == req["offset"], "wrong trace")
    check(w.final.pc.seg == len(ports)+6 and w.final.pc.off == 0, "wrong return pc")
    ops = journal(vm, len(ports)+3, req)
    used = size(vm, 2+ports.index("range_check")) if "range_check" in ports else 0
    results = span(vm, out.result.begin, out.result.end)
    writes = [(int(x.key), int(x.value)) for x in out.writes[:out.written]] if out.written else []
    events = [tuple(span(vm, a.begin, a.end) for a in (x.keys, x.data))
              for x in out.events[:out.emitted]] if out.emitted else []
    return dict(steps=out.steps, used=used, remaining=out.gas, panic=bool(out.panic),
                values=results, ops=ops, calls=out.syscalls, writes=writes, events=events)


def run(handle, req, ports, state, flags):
    w = Ptr()
    limits = Limits(48, 16384, 4096, 1024, 8192, 64, 64, 64, 256, 512, 4096, flags)
    rc = worker(handle, KINDS[req["kind"]], felt(req["selector"]), 2, limits, c.byref(w))
    check(rc == 0, ("worker", error(rc)))
    try:
        slots = (Slot * len(state))(*(Slot(felt(k), felt(v)) for k, v in sorted(state.items())))
        args = words(req["args"])
        r = Request(felt(req["caller"]), felt(req["owner"]), req["budget"], req["limit"],
                    args, len(args), slots, len(slots))
        out = Receipt()
        # Check the exact prefix on the same worker, then retry without reset.
        r.steps = req["steps"] - 1
        rc = call(w, r, out)
        check(rc == 9 and out.steps == r.steps and not (out.panic or out.written or out.emitted),
              ("one short", req["name"], error(rc), out.steps, r.steps))
        r.steps = req["limit"]
        rc = call(w, r, out)
        check(rc == 0, ("call", req["name"], error(rc), out.steps, req["steps"]))
        captured = []
        def sink(_, ptr):
            try:
                captured.append(observe(ptr.contents, out, req, ports, flags & 1))
            except Exception as ex:
                captured.append(ex)
            return 0
        check(export(w, Sink(sink), None) == 0, "witness export")
        result, = captured
        if isinstance(result, Exception):
            raise result
        return result
    finally:
        free(w)


def expected(req):
    result = {k: req[k] for k in ("steps", "used", "remaining", "panic", "values", "ops")}
    live = [] if req["panic"] else req["ops"]
    result.update(calls=len(req["ops"]),
                  writes=[tuple(x["words"]) for x in live if x["tag"] == "StorageWrite"],
                  events=[(x["keys"], x["data"]) for x in live if x["tag"] == "EmitEvent"])
    return result


def exercise(engine, raw, case):
    handle = image(engine, raw)
    state = {}
    try:
        for t in case["requests"]:
            entry, = [e for e in case["entries"] if e["kind"] == t["kind"] and e["selector"] == t["selector"]]
            got = run(handle, t, entry["ports"], state, 0)
            checked = run(handle, t, entry["ports"], state, 3)
            check(got == checked == expected(t), (case["label"], t["name"], got, expected(t)))
            state.update(got["writes"])
        return got["values"]
    finally:
        release(handle)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--linked", type=Path, required=True, help="tests/metered/linked.py from #238")
    p.add_argument("--classes", type=Path, required=True)
    p.add_argument("--hc", type=Path, required=True)
    p.add_argument("--scarb", type=Path)
    args = p.parse_args()
    check(sha256(args.linked.read_bytes()).hexdigest() == LINKED, "wrong #238 linked reader")
    spec = importlib.util.spec_from_file_location("linked", args.linked)
    linked = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(linked)
    original = linked.make_case
    images = {}
    def collect(name, code, steps):
        images[name] = code
        return original(name, code, steps)
    linked.make_case = collect
    cases = list(linked.stock(args.hc, args.classes))
    if args.scarb:
        cases += list(linked.allowance(args.hc, args.scarb.resolve()))
    engine = Ptr()
    check(create(1, 0, c.byref(engine)) == 0, "engine")
    try:
        last = {}
        for case in cases:
            label = case["label"]
            print(label, len(case["requests"]), flush=True)
            last[label] = exercise(engine, images[label], case)
        if args.scarb:
            check(last["allowance_reference"] == [95, 5, 15] and
                  last["allowance_mutant"] == [79, 21, 0], "allowance guard mutation escaped")
        reqs = [t for case in cases for t in case["requests"]]
        check(len(reqs) == (279 if args.scarb else 265), "missing observations")
        print(len(reqs), "calls,", sum(t["steps"] for t in reqs), "steps per engine,",
              sum(t["panic"] for t in reqs), "panics, all short prefixes rejected")
    finally:
        destroy(engine)


if __name__ == "__main__":
    main()
