"""Check fee.c against pinned versioned JSON using Python integer arithmetic."""

import argparse
from collections import Counter
import ctypes as c
from hashlib import sha256
from functools import partial
from types import SimpleNamespace
import schedules
import json
from pathlib import Path
import random
import subprocess

ROOT = Path(__file__).resolve().parent
PINS = {
    "667326aa18078a851ba874e8316c9375a23efab5c0a8f7eceb530617ca046038",
    "10b3e75f1413fb232525a7ee58375bc0e7b867a12828d9574ec84b05d7e3c6d3",
}
Word = c.c_ulong
Felt = Word * 4
BUILTINS = ("none", "output", "range_check", "range_check96", "bitwise", "pedersen",
            "poseidon", "ec_op", "keccak", "segment_arena", "ecdsa", "add_mod", "mul_mod")
KINDS = ("InvokeFunction", "Declare", "DeployAccount", "L1Handler", "Declare")
BF_FEE_BOUNDS, BF_FEE_BALANCE = 4, 5


class Gas(c.Structure):
    _fields_ = [(name, Word) for name in ("l1", "l2", "data")]

    def amounts(self):
        return self.l1, self.l2, self.data


class Prices(c.Structure):
    _fields_ = [(name, Felt) for name in ("l1", "l2", "data")]


class Spec(c.Structure):
    _fields_ = [("prices", Prices), ("max_prices", Prices), ("bounds", Gas),
                ("max_fee", Felt), ("tip", Word), ("mode", c.c_int), ("blob", c.c_int)]


class Vm(c.Structure):
    _fields_ = [("steps", Word), ("holes", Word), ("blake", Word),
                ("builtins", Word * len(BUILTINS))]

    def counters(self):
        used = Counter(n_steps=self.steps + self.holes)
        for name, count in zip(BUILTINS, self.builtins, strict=True):
            if name == "segment_arena":
                used["n_steps"] += 10 * count
            elif count:
                used[name + "_builtin"] = count
        return used


class Usage(c.Structure):
    _names = ("calldata signature code_bytes proof event_keys event_data messages "
              "payload_words modified_contracts storage_updates class_updates "
              "compiled_updates allocated sierra reverted_sierra reverted_steps").split()
    _fields_ = [("kind", c.c_int)] + [(name, Word) for name in _names] + [("vm", Vm)]


class Bill(c.Structure):
    _fields_ = [("gas", Gas), ("da", Gas), ("fee", Felt)]


def check(actual, expected, context):
    if actual != expected:
        raise ValueError((context, actual, expected))


def ceil(x, y):
    return -(-x // y)


def felt(amount):
    if not 0 <= amount < 1 << 128:
        raise ValueError(amount)
    return Felt(amount % (1 << 64), amount >> 64)


def integer(value):
    return sum(v << (64*j) for j, v in enumerate(value))


def counters(row, n=1):
    factor = row.get("scaling_factor", 1)
    row = row.get("resources", row)
    counts = dict(n_steps=row["n_steps"], **row["builtin_instance_counter"])
    counts["n_steps"] += row["n_memory_holes"]
    return Counter({k: ceil(v * n, factor) for k, v in counts.items()})


def os_cost(row, length):
    constant = counters(row.get("constant", row))
    if "calldata_factor" in row:
        constant += counters(row["calldata_factor"], length)
    return constant


def syscalls(lib, cfg):
    k = cfg["os_constants"]
    step = k["step_gas_cost"]
    base = k["syscall_base_gas_cost"]["step_gas_cost"] * step
    rows = cfg["os_resources"]["execute_syscalls"]
    check(len(rows), 36, "syscall count")
    for idx, (name, row) in enumerate(rows.items()):
        for n in (0, 1, 21, 4096):
            expected = os_cost(row, n)
            vm, debit = Vm(), Word()
            check(lib.bf_fee_syscall(c.byref(vm), idx, n, c.byref(debit)), 0, name)
            check(vm.counters(), expected, name)
            total = expected.pop("n_steps") * step
            total += sum(k["builtin_gas_costs"][b.removesuffix("_builtin")] * v
                         for b, v in expected.items())
            if "syscall_gas_costs" in k:
                raw = k["syscall_gas_costs"].get(name, 0)
                weights = dict(k["builtin_gas_costs"], step_gas_cost=step,
                               syscall_base_gas_cost=base, memory_hole_gas_cost=k["memory_hole_gas_cost"])
                total = raw if isinstance(raw, int) else sum(q * weights[t] for t, q in raw.items())
            else:
                total = max(total, base)
            check(vm.holes, row.get("constant", row)["n_memory_holes"], name)
            charge = total if name == "KeccakRound" else max(0, total - base)
            check(debit.value, charge, name)


def overhead(cfg, u, words, blob):
    os = cfg["os_resources"]
    counts = os_cost(os["execute_txs_inner"][KINDS[u.kind]], u.calldata)
    if blob and os["compute_os_kzg_commitment_info"]["n_steps"]:
        counts.update(counters(os["compute_os_kzg_commitment_info"], words))
        counts.update(n_steps=55*(words//10) + 18*((words % 10)//2) + 3*(words % 2) + 21,
                      poseidon_builtin=words//2 + 1)
    return counts


def sierra_per_l1(cfg):
    rate, divisor = cfg["vm_resource_fee_cost"]["n_steps"]
    return divisor * cfg["os_constants"]["step_gas_cost"] // rate


def vector(lib, cfg, u, s):
    words = (2 * (u.modified_contracts + u.storage_updates + u.compiled_updates)
             + u.class_updates)
    counts = overhead(cfg, u, words, s.blob)
    os = Vm()
    check(lib.bf_fee_os(u, s.blob, os), 0, "OS resources")
    check(os.counters(), counts, "OS resources")
    counts.update(u.vm.counters())
    counts["n_steps"] += u.reverted_steps
    rates = cfg["vm_resource_fee_cost"]
    weights = dict(n_steps=rates["n_steps"], **rates["builtins"])
    l1_vm = max(ceil(count * weights[k][0], weights[k][1]) for k, count in counts.items())
    l1_vm = max(l1_vm, u.vm.blake * ceil(cfg["os_constants"]["builtin_gas_costs"]["blake"],
                                        sierra_per_l1(cfg)))
    all_gas = s.mode in (0, 3)
    prices = cfg["archival_data_gas_costs" if all_gas else "deprecated_l2_resource_gas_costs"]

    def price(k, count):
        n, d = prices[k]
        return n * count // d

    archival = (price("gas_per_data_felt", u.calldata + u.signature)
                + price("gas_per_data_felt", price("event_key_factor", u.event_keys) + u.event_data)
                + price("gas_per_code_byte", u.code_bytes) + price("gas_per_proof", u.proof))
    naive = words * (612 - 612 // 10)
    reduction = u.modified_contracts * (32 - 6) * (16 - 4) + (32 - 12) * (16 - 4)
    da = (0, 0, words * 32) if s.blob else (max(0, naive - reduction), 0, 0)
    alloc = cfg["allocation_cost"]["blob_cost" if s.blob else "gas_cost"]
    l1, l2, data = [x + u.allocated * alloc[k] for x, k in
                    zip(da, ("l1_gas", "l2_gas", "l1_data_gas"), strict=True)]
    inbound = u.kind == 3
    msg_words = 3 * u.messages + u.payload_words + inbound * (5 + u.calldata)
    l1 += msg_words * (512 + 612) + 20000 * u.messages + inbound * 5000
    l1 += 375 * 4 * u.messages + 256 * (2 * u.messages + u.payload_words)
    l1 += inbound * (375 * 5 + 256 * (3 + u.calldata))
    sierra = u.sierra + u.reverted_sierra
    if all_gas:
        l2 += l1_vm * sierra_per_l1(cfg) + sierra + archival
    else:
        l1 += l1_vm + ceil(sierra, sierra_per_l1(cfg)) + archival
    return (l1, l2, data), da


def bounds(lib, cfg, u, s, bill, prices, i):
    # Prices include the L2 tip. L1-only limits round up each lane.
    def cost(gas):
        return sum(x*y for x, y in zip(gas, prices, strict=True))

    def l1(gas):
        a, b, d = gas
        return a + ceil(b, sierra_per_l1(cfg)) + ceil(d * prices[2], prices[0])

    words = 5 if u.kind == 2 else 4
    steps = overhead(cfg, u, words, True)["n_steps"]
    rate, divisor = cfg["vm_resource_fee_cost"]["n_steps"]
    vm = ceil(steps * rate, divisor)
    minimum = (0 if s.blob else 551*words - 552, 0, 32*words if s.blob else 0)
    minimum = ((minimum[0], vm*sierra_per_l1(cfg), minimum[2]) if s.mode == 0 else
               (minimum[0] + vm, 0, minimum[2]))
    result = Gas()
    check(lib.bf_fee_minimum(s, u, result), 0, i)
    check(result.amounts(), minimum, ("minimum", i))
    s.max_prices = s.prices
    s.max_fee = felt(cost(minimum))
    s.bounds = Gas(l1(minimum)) if s.mode == 1 else Gas(*minimum)
    commitment = s.bounds.l1 * prices[0] if s.mode == 1 else cost(minimum)
    check(lib.bf_fee_pre(s, u, felt(commitment), Felt()), 0, ("committed", i))
    check(lib.bf_fee_pre(s, u, felt(commitment - 1), Felt()), BF_FEE_BALANCE,
          ("underfunded", i))

    actual = bill.gas.amounts()
    s.bounds = Gas(l1(actual)) if s.mode == 1 else Gas(*actual)
    s.max_fee = bill.fee
    fee = Felt()
    check(lib.bf_fee_post(s, bill, bill.fee, Felt(), fee), 0, ("exact", i))
    check(integer(fee), cost(actual), i)
    if s.mode == 0:
        caps = list(actual)
        lane = next(j % 3 for j in range(i, i+3) if caps[j % 3])
        caps[lane] -= 1
        s.bounds = Gas(*caps)
        clipped = cost(caps)
    elif s.mode == 1:
        s.bounds.l1 -= 1
        clipped = s.bounds.l1 * prices[0]
    else:
        clipped = cost(actual) - 1
        s.max_fee = felt(clipped)
    check(lib.bf_fee_post(s, bill, Felt(), Felt(), fee), BF_FEE_BOUNDS, ("overdraft", i))
    check(integer(fee), clipped, ("clipped", i))


def cases(lib, cfg, count, rust, version=None):
    inputs, expected = [], []
    rng = random.Random(144)
    for i in range(count):
        rand = rng.randrange
        u, s, bill = Usage(), Spec(), Bill()
        u.kind = i % 5
        s.mode = (3 if u.kind == 3 else 2 if u.kind == 4 else rand(3))
        s.blob = rand(2)
        s.tip = 0 if s.mode >= 2 else rand(1 << 64)
        u.calldata = rand(5001) if u.kind not in (1, 4) else 0
        u.signature = rand(128) if u.kind != 3 else 0
        u.proof = int(u.kind == 0 and s.mode == 0 and rand(2))
        u.code_bytes = rand(200000) if u.kind in (1, 4) else 0
        u.event_keys, u.event_data = rand(1024), rand(4096)
        u.messages = rand(4)
        u.payload_words = rand(128) if u.messages else 0
        u.modified_contracts, u.storage_updates = rand(250), rand(500)
        u.allocated = rand(u.storage_updates + 1)
        u.class_updates, u.compiled_updates = rand(15), rand(3)
        u.sierra, u.reverted_sierra = rand(100000000), rand(10000000)
        u.reverted_steps = rand(500000)
        u.vm.steps, u.vm.holes = rand(500000), rand(10000)
        # Rotate a dominant primitive so every lane can win the maximum.
        if i % 14 == 13:
            u.vm.blake = rand(100000)
        elif i % 14:
            u.vm.builtins[i % 14] = rand(100000)
        prices = [rand(1, 1 << 80) for _ in range(3)]
        s.prices = Prices(*map(felt, prices))
        gas, da = vector(lib, cfg, u, s)
        if rust:
            fields = [*prices, s.tip, s.mode, s.blob, u.kind,
                      *(getattr(u, name) for name in Usage._names),
                      u.vm.steps, u.vm.holes, u.vm.blake, *u.vm.builtins[1:]]
            inputs.append(" ".join(map(str, fields)))
        prices[1] += s.tip if cfg["enable_tip"] else 0
        charge = 0 if u.kind in (3, 4) else sum(x*y for x, y in zip(gas, prices, strict=True))
        check(lib.bf_fee_compute(c.byref(s), c.byref(u), c.byref(bill)), 0, i)
        check(bill.gas.amounts(), gas, i)
        check(bill.da.amounts(), da, i)
        actual_fee = integer(bill.fee)
        check(actual_fee, charge, i)
        if u.kind < 3:
            bounds(lib, cfg, u, s, bill, prices, i)
        if rust:
            expected.append((*bill.gas.amounts(), *bill.da.amounts(), actual_fee))
    if rust:
        args = [rust.resolve()] + ([version] if version else [])
        result = subprocess.run(args, input="\n".join(inputs) + "\n",
                                text=True, stdout=subprocess.PIPE, check=True)
        for i, (line, values) in enumerate(zip(result.stdout.splitlines(), expected, strict=True)):
            check(tuple(map(int, line.split())), values, ("Blockifier", i, inputs[i]))
        print(f"{count} fee vectors also matched the Rust Blockifier oracle")


def rules(lib, version):
    """The functions of fee.c for one version, without the argument that names it."""
    arguments = {
        "syscall": [c.POINTER(Vm), c.c_int, Word, c.POINTER(Word)],
        "os": [c.POINTER(Usage), c.c_int, c.POINTER(Vm)],
        "minimum": [c.POINTER(Spec), c.POINTER(Usage), c.POINTER(Gas)],
        "pre": [c.POINTER(Spec), c.POINTER(Usage), Felt, Felt],
        "post": [c.POINTER(Spec), c.POINTER(Bill), Felt, Felt, Felt],
        "compute": [c.POINTER(Spec), c.POINTER(Usage), c.POINTER(Bill)],
    }
    schedule = lib.bf_schedule(version.encode())
    if not schedule:
        raise ValueError(version)
    bound = SimpleNamespace()
    for name, types in arguments.items():
        func = getattr(lib, f"bf_fee_{name}_at")
        func.argtypes = [c.c_void_p, *types]
        setattr(bound, "bf_fee_" + name, partial(func, schedule))
    return bound


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("constants", type=Path, help="0.14.4 JSON or pinned resources directory")
    parser.add_argument("--count", type=int, default=10000, help="cases per version, multiple of 5")
    parser.add_argument("--lib", type=Path, default=ROOT / "build/libblockifier.so")
    parser.add_argument("--rust", type=Path, help="path to the compiled fees.rs oracle")
    args = parser.parse_args()
    if args.count <= 0 or args.count % 5:
        parser.error("count must be positive and divisible by 5")
    lib = c.CDLL(str(args.lib.resolve()))
    lib.bf_schedule.argtypes = [c.c_char_p]
    lib.bf_schedule.restype = c.c_void_p
    if args.constants.is_dir():
        for version in schedules.PINS:
            cfg = schedules.load(args.constants, version)
            bound = rules(lib, version)
            syscalls(bound, cfg)
            cases(bound, cfg, args.count, args.rust, version)
            print(version, "passed")
    else:
        raw = args.constants.read_bytes()
        if sha256(raw).hexdigest() not in PINS:
            raise ValueError("Expected pinned 0.14.4 constants")
        cfg = json.loads(raw)
        bound = rules(lib, "0.14.4")
        syscalls(bound, cfg)
        cases(bound, cfg, args.count, args.rust, "0.14.4")
    print(f"Per version: 36 syscall rows x 4 lengths, {args.count} fee vectors and "
          f"{3*args.count//5} bounds cases matched")


if __name__ == "__main__":
    main()
