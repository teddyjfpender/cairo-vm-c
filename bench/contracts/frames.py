"""Prepare raw CPU workloads from the pinned 0.14.4 mainnet capture.

Trusted, local fixtures only. Execute real CASM with an intentionally narrow
hint host, enforce the measured entry point's ABI and check recorded effects.
Keep host-provided cells separate from program-produced cells for replay.
"""
import collections
import ctypes as c
import gzip
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import vm

HASH = {
    "execution": "4b20af9c74d04c52fe3cc40aaab3e0af9d5d36cab135aa7478713f4ae9e5a41d",
    "modern": "b3fad33878181f949c7ead5799ddb420bee7831aecffd5b6620a0f2943665ac0",
}
# Block height, transaction index, root, preorder invocation index.
PICKS = {
    "strk": (20061000, 0, "execute", 1),
    "eth": (20061000, 0, "execute", 2),
    "fee": (20061000, 0, "fee_transfer", 0),
    "ekubo-read": (20061007, 1, "execute", 19),
    "ekubo-swap": (20061007, 1, "execute", 24),
}
# Starknet 0.14.4 builtin price vector. Inject a generous fixed gas budget.
PRICES = [4050, 583, 4085, 491, 230, 604]
GAS = 1_110_000_000
# blockifier_versioned_constants_0_14_4.json, os_resources.execute_syscalls.
# Compiled CASM has already charged the 100-step base. Each step costs
# 100 and each range check 70. None of these calls have a linear factor.
OUT_OF_GAS = int.from_bytes(b"Out of gas", "big")
DEBIT = {"GetExecutionInfo": 1240, "StorageRead": 14070,
         "StorageWrite": 49970, "EmitEvent": 0}
B128 = 1 << 128
# C ABI tag, number of input cells, cells per instance.
BUILTINS = {"pedersen": (5, 2, 3), "range_check": (2, 1, 1), "bitwise": (4, 2, 5)}

step = vm.bind("step", c.c_int, vm.Ptr)
attach = vm.bind("bind", c.c_int, vm.Ptr, c.c_long, c.c_int)
validate = vm.bind("validate", c.c_int, vm.Ptr, c.c_long, c.POINTER(vm.Addr))


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def checked(code):
    check(code == 0, vm.error(code).decode())


def read_archive(path, name):
    raw = (Path(path) / (name + ".json.gz")).read_bytes()
    check(hashlib.sha256(raw).hexdigest() == HASH[name], name + " archive checksum")
    return json.loads(gzip.decompress(raw))


def walk(invocation):
    yield invocation
    for call in invocation["calls"]:
        yield from walk(call)


def hexes(values):
    return [int(x, 16) for x in values]


def update(diff, state):
    for contract in diff["storage_diffs"]:
        address = int(contract["address"], 16)
        for entry in contract["storage_entries"]:
            state[address, int(entry["key"], 16)] = int(entry["value"], 16)


def workloads(path):
    """Yield pinned CASM, invocation and state before each chosen transaction."""
    capture = read_archive(path, "execution")
    modern = read_archive(path, "modern")
    state = {(int(a, 16), int(k, 16)): int(v, 16)
             for t, a, k, v in capture["reads"] if t == "S"}
    for height in range(capture["height"] + 1, max(p[0] for p in PICKS.values()) + 1):
        block = modern[f"{height}.json"]
        for index, trace in enumerate(block["traces"]):
            tx = trace["trace_root"]
            previous = {}
            for name, (h, i, method, k) in PICKS.items():
                if (h, i) != (height, index):
                    continue
                call = list(walk(tx[method + "_invocation"]))[k]
                check(not call["calls"] and not call["is_reverted"], "expected successful leaf")
                casm = capture["classes"][call["class_hash"]]["class"]
                addr = int(call["contract_address"], 16)
                storage = {slot: v for (a, slot), v in state.items() if a == addr}
                if name == "fee":
                    # The first STRK transfer and fee debit share a sender.
                    storage.update(previous[addr])
                if name == "ekubo-swap":
                    # Execute the pool lock up to its first external call.
                    lock = list(walk(tx["execute_invocation"]))[22]
                    check(lock["calls"][0]["calls"][0] == call, "unexpected lock path")
                    check(lock["class_hash"] == call["class_hash"], "unexpected lock class")
                    prefix = Lock(casm, lock, storage).run()
                    check(prefix.interrupted, "lock did not request callback")
                    storage = prefix.storage
                if name == "strk":
                    previous[addr] = Frame(casm, call, storage).run().writes
                yield name, casm, call, storage, tx
            update(tx["state_diff"], state)


def cell(x):
    return {"ptr": list(x)} if isinstance(x, tuple) else {"felt": str(x)}


def add(address, displacement):
    return (address[0], address[1] + displacement)


def put(data, address, value):
    s, o = address
    while len(data) < s:
        data.append([])
    cells = data[s - 1]
    if o >= len(cells):
        cells.extend([None] * (1 + o - len(cells)))
    check(cells[o] in (None, cell(value)), "conflicting host writes")
    cells[o] = cell(value)


class Frame:
    """One isolated entry point. The host models only the paths taken here."""

    def __init__(self, casm, call, storage):
        self.call = call
        self.storage = dict(storage)
        self.hints = dict(casm["hints"])
        entry, = [e for e in casm["entry_points_by_type"]["EXTERNAL"]
                  if e["selector"] == call["entry_point_selector"]]
        self.pc = entry["offset"]
        self.builtins = entry["builtins"]
        self.words = hexes(casm["bytecode"]) + [0x208B7FFF7FFF7FFE]
        self.initial = [[]]
        for _ in self.builtins:
            self.initial.append([])
        self.cost = self.segment(PRICES)
        self.system = self.segment([])
        args = hexes(call["calldata"])
        calldata = self.segment(args)
        ret_fp = self.segment([])
        self.stop = self.segment([])
        stack = [(2 + i, 0) for i in range(len(self.builtins))]
        stack += [GAS, self.system, calldata, add(calldata, len(args)), ret_fp, self.stop]
        self.initial[0] = [cell(v) for v in stack]
        self.preload = [list(s) for s in self.initial]
        self.journal = []
        self.events = []
        self.writes = {}
        self.histogram = collections.Counter()
        self.steps = 0
        self.rows = []

    def segment(self, values):
        self.initial.append([cell(v) for v in values])
        return len(self.initial), 0

    def scenario(self, raw=False):
        return dict(program=list(map(str, self.words)), data=self.initial if raw else self.preload,
                    cost_ptr=list(self.cost), pc=self.pc, ap=len(self.initial[0]),
                    fp=len(self.initial[0]), extensions=[False]*3, strict_v4=True,
                    public_input=[], public_output=[], steps=self.steps)

    def read(self, at, delta=0):
        a = add(at, delta)
        value = vm.read(self.v, vm.Addr(*a))
        if value.kind == 1:
            return int(value.v.f)
        check(value.kind == 2, f"missing cell {a}")
        return value.v.p.seg, value.v.p.off

    def write(self, at, value):
        checked(vm.write(self.v, vm.Addr(*at), vm.Value.parse(cell(value))))
        put(self.preload, at, value)

    def allocate(self, values=()):
        self.preload.append([])
        at = (len(self.preload), 0)
        for i, value in enumerate(values):
            self.write(add(at, i), value)
        return at

    def address(self, d):
        base = {"AP": self.reg.ap, "FP": self.reg.fp}[d["register"]]
        return 1, base + d["offset"]

    def operand(self, op):
        if "Immediate" in op:
            return int(op["Immediate"], 16)
        if "Deref" in op:
            return self.read(self.address(op["Deref"]))
        if "DoubleDeref" in op:
            ref, off = op["DoubleDeref"]
            return self.read(self.read(self.address(ref)), off)
        pair = op["BinOp"]
        a = self.read(self.address(pair["a"]))
        b = self.operand(pair["b"])
        if pair["op"] == "Mul":
            return a * b % vm.P
        check(pair["op"] == "Add", pair)
        return add(a, b) if isinstance(a, tuple) else (a + b) % vm.P

    def hint(self, item):
        (name, fields), = item.items()
        self.histogram[name] += 1

        def get(key):
            return self.operand(fields[key])

        def set_value(key, value):
            self.write(self.address(fields[key]), value)

        def limbs(key, count):
            return sum(get(key + str(i)) << (i * 128) for i in range(count))

        def split(key, count, value):
            for i in range(count):
                value, word = divmod(value, B128)
                set_value(key + str(i), word)
            check(value == 0, "limb overflow")

        if name == "SystemCall":
            self.syscall(get("system"))
        elif name == "AllocSegment":
            set_value("dst", self.allocate())
        elif name in ("TestLessThan", "TestLessThanOrEqual"):
            x, y = get("lhs"), get("rhs")
            set_value("dst", int(x < y if name == "TestLessThan" else x <= y))
        elif name == "LinearSplit":
            v, s = get("value"), get("scalar")
            x = min(get("max_x"), v // s)
            set_value("x", x)
            set_value("y", v - x * s)
        elif name == "DivMod":
            q, r = divmod(get("lhs"), get("rhs"))
            set_value("quotient", q)
            set_value("remainder", r)
        elif name == "WideMul128":
            high, low = divmod(get("lhs") * get("rhs"), B128)
            set_value("high", high)
            set_value("low", low)
        elif name in ("Uint256DivMod", "Uint512DivModByUint256"):
            count = 2 if name == "Uint256DivMod" else 4
            q, r = divmod(limbs("dividend", count), limbs("divisor", 2))
            split("quotient", count, q)
            split("remainder", 2, r)
        else:
            raise ValueError(item)

    def span(self, start, end):
        check(start[0] == end[0] and start[1] <= end[1], (start, end))
        return [self.read(start, i) for i in range(end[1] - start[1])]

    def syscall(self, at):
        check(at == self.system, ("bad system pointer", at, self.system))
        name = self.read(at).to_bytes(32, "big").lstrip(b"\0").decode("ascii")
        size = {"GetExecutionInfo": 2, "StorageRead": 4, "StorageWrite": 5, "EmitEvent": 6}[name]
        request = [self.read(at, i) for i in range(size)]
        if name in ("StorageRead", "StorageWrite"):
            check(request[2] == 0 and all(isinstance(x, int) for x in request[3:]),
                  "malformed storage request")
        response = [request[1] - DEBIT[name], 0]
        if request[1] < DEBIT[name]:
            # Blockifier: unchanged gas, failure, 'Out of gas' in a new segment.
            error = self.allocate([OUT_OF_GAS])
            response = [request[1], 1, error, add(error, 1)]
        elif name == "GetExecutionInfo":
            info = hexes(self.call[k] for k in ("caller_address", "contract_address", "entry_point_selector"))
            response.append(self.allocate([self.allocate(), self.allocate(), *info]))
        elif name == "EmitEvent":
            self.events.append((self.span(*request[2:4]), self.span(*request[4:6])))
        else:
            check(request[2] == 0, "unexpected storage domain")
            key = request[3]
            if name == "StorageRead":
                response.append(self.storage[key])
            else:
                self.storage[key] = self.writes[key] = request[4]
        for i, value in enumerate(response, size):
            self.write(add(at, i), value)
        self.system = add(at, size + len(response))
        self.journal.append(dict(name=name, at=at, request=request, response=response))

    def finish(self):
        ap = 1, self.reg.ap
        check(self.read(ap, -4) == self.system, "system segment stop")
        check(self.read(ap, -3) == 0, "contract reverted")
        output = self.span(self.read(ap, -2), self.read(ap, -1))
        expected = hexes(self.call["result"])
        check(output == expected, ("return data", output, expected))
        events = [(hexes(e["keys"]), hexes(e["data"])) for e in self.call["events"]]
        check(self.events == events, ("event mismatch", self.events, events))
        for i, name in enumerate(self.builtins):
            seg = 2 + i
            stop = vm.Addr()
            checked(validate(self.v, seg, c.byref(stop)))
            check(self.read(ap, i - len(self.builtins) - 5) == (seg, stop.off), "builtin stop")
            _, inputs, width = BUILTINS[name]
            for off in range(vm.size(self.v, seg)):
                if off % width >= inputs and vm.read(self.v, vm.Addr(seg, off)).kind:
                    put(self.preload, (seg, off), self.read((seg, off)))
        self.gas_spent = GAS - self.read(ap, -5)
        self.data = [[vm.read(self.v, vm.Addr(s, i)).export() for i in range(vm.size(self.v, s))]
                     for s in range(1, len(self.preload) + 1)]

    def run(self):
        caps = [len(self.words) + 1, 65536] + [2048] * 64
        code = (vm.Felt * len(self.words))(*(vm.Felt.parse(str(x)) for x in self.words))
        p = vm.program(code, len(code))
        check(p, "program allocation")
        self.v = None
        try:
            self.v = vm.new(p, (vm.Word * len(caps))(*caps), len(caps), 0)
            check(self.v, "VM allocation")
            vm.require_v4(self.v, True)
            for i, name in enumerate(self.builtins):
                checked(attach(self.v, i + 2, BUILTINS[name][0]))
            checked(vm.write(self.v, vm.Addr(0, len(code)), vm.Value.parse(cell(self.cost))))
            vm.load(self.initial, self.v)
            ap = len(self.initial[0])
            vm.start(self.v, vm.Regs(vm.Addr(0, self.pc), ap, ap))
            for self.steps in range(32769):
                self.reg = vm.regs(self.v)
                self.rows.append(self.reg.row())
                if tuple(self.rows[-1][:2]) == self.stop:
                    self.finish()
                    return self
                for item in self.hints.get(self.reg.pc.off, []):
                    self.hint(item)
                checked(step(self.v))
            raise ValueError("step budget exhausted")
        except Callback:
            return self
        except Exception as e:
            raise ValueError(f"step {self.steps}, regs {vm.regs(self.v).row()}") from e
        finally:
            vm.free(self.v)
            vm.release(p)


class Callback(Exception):
    pass


class Lock(Frame):
    interrupted = False

    def syscall(self, at):
        if self.read(at) != int.from_bytes(b"CallContract", "big"):
            return super().syscall(at)
        callback, = self.call["calls"]
        args = self.span(self.read(at, 4), self.read(at, 5))
        check(args == hexes(callback["calldata"]), "callback arguments")
        check(self.read(at, 2) == int(callback["contract_address"], 16), "callback address")
        check(self.read(at, 3) == int(callback["entry_point_selector"], 16), "callback selector")
        self.interrupted = True
        raise Callback


def prepared(path):
    """Check the archive's transfer storage diff and Ekubo persistent writes."""
    transfers = {}
    for name, casm, call, storage, tx in workloads(path):
        frame = Frame(casm, call, storage).run()
        address = int(call["contract_address"], 16)
        if name in ("strk", "eth", "fee"):
            transfers.update({(address, k): v for k, v in frame.writes.items()})
            if name == "fee":
                expected = {}
                update(tx["state_diff"], expected)
                check(expected.items() <= transfers.items(), "ERC20 state diff mismatch")
        if name == "ekubo-swap":
            # Intra-lock debt bookkeeping is cleared later by the caller.
            expected = {}
            update(tx["state_diff"], expected)
            persistent = {k: v for (a, k), v in expected.items()
                          if a == address and k in frame.writes}
            check(len(persistent) == 2 and persistent.items() <= frame.writes.items(),
                  "Ekubo persistent state mismatch")
        yield name, frame


def cases(path):
    for name, frame in prepared(path):
        yield name, frame.scenario()


if __name__ == "__main__":
    for name, frame in prepared(sys.argv[1]):
        print(name, frame.steps, "steps,", len(frame.journal), "syscalls,", frame.gas_spent,
              "gas units in isolated frame")
