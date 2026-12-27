"""Check fee.c against pinned 0.14.4 JSON using Python integer arithmetic."""

import argparse
from collections import Counter
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
import random

ROOT = Path(__file__).resolve().parents[1]
PINS = {
    "667326aa18078a851ba874e8316c9375a23efab5c0a8f7eceb530617ca046038",
    "10b3e75f1413fb232525a7ee58375bc0e7b867a12828d9574ec84b05d7e3c6d3",
}
Word = c.c_ulong
Felt = Word * 4
BUILTINS = ("none", "output", "range_check", "range_check96", "bitwise", "pedersen",
            "poseidon", "ec_op", "keccak", "segment_arena", "ecdsa", "add_mod", "mul_mod")
KINDS = ("InvokeFunction", "Declare", "DeployAccount", "L1Handler", "Declare")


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


def counters(row, n=1):
    factor = row.get("scaling_factor", 1)
    row = row.get("resources", row)
    counts = dict(n_steps=row["n_steps"], **row["builtin_instance_counter"])
    check(row["n_memory_holes"], 0, "OS holes")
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
            charge = total if name == "KeccakRound" else max(0, total - base)
            check(debit.value, charge, name)


def vector(cfg, u, s):
    os = cfg["os_resources"]
    words = (2 * (u.modified_contracts + u.storage_updates + u.compiled_updates)
             + u.class_updates)
    counts = os_cost(os["execute_txs_inner"][KINDS[u.kind]], u.calldata)
    if s.blob:
        counts.update(counters(os["compute_os_kzg_commitment_info"], words))
        counts.update(n_steps=55*(words//10) + 18*((words % 10)//2) + 3*(words % 2) + 21,
                      poseidon_builtin=words//2 + 1)
    counts.update(u.vm.counters())
    counts["n_steps"] += u.reverted_steps
    rates = cfg["vm_resource_fee_cost"]
    weights = dict(n_steps=rates["n_steps"], **rates["builtins"])
    l1_vm = max(ceil(count * weights[k][0], weights[k][1]) for k, count in counts.items())
    l1_vm = max(l1_vm, u.vm.blake * ceil(cfg["os_constants"]["builtin_gas_costs"]["blake"],
                                        40000))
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
        l2 += l1_vm * 40000 + sierra + archival
    else:
        l1 += l1_vm + ceil(sierra, 40000) + archival
    return (l1, l2, data), da


def cases(lib, cfg, count):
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
        s.prices = Prices(*(Felt(p % (1 << 64), p >> 64) for p in prices))
        gas, da = vector(cfg, u, s)
        prices[1] += s.tip
        charge = 0 if u.kind in (3, 4) else sum(x*y for x, y in zip(gas, prices, strict=True))
        check(lib.bf_fee_compute(c.byref(s), c.byref(u), c.byref(bill)), 0, i)
        check(bill.gas.amounts(), gas, i)
        check(bill.da.amounts(), da, i)
        check(sum(v << (64*j) for j, v in enumerate(bill.fee)), charge, i)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("constants", type=Path)
    parser.add_argument("--lib", type=Path, default=ROOT / "build/libblockifier.so")
    args = parser.parse_args()
    raw = args.constants.read_bytes()
    if sha256(raw).hexdigest() not in PINS:
        raise ValueError("Expected pinned 0.14.4 constants")
    cfg = json.loads(raw)
    lib = c.CDLL(str(args.lib.resolve()))
    lib.bf_fee_syscall.argtypes = [c.POINTER(Vm), c.c_int, Word, c.POINTER(Word)]
    lib.bf_fee_compute.argtypes = [c.POINTER(Spec), c.POINTER(Usage), c.POINTER(Bill)]
    syscalls(lib, cfg)
    cases(lib, cfg, 10000)
    print("36 syscall rows x 4 lengths and 10000 fee vectors matched")


if __name__ == "__main__":
    main()
