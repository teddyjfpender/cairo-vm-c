"""Pre-fee accounting for Invoke v3 with all bounds, 0.14.4 and BLOB DA.

See protocol/execution/blockifier at f358b43c, especially fee/{receipt,
resources,fee_utils}.rs, transaction/account_transaction.rs and
blockifier_versioned_constants.rs. All counts come from live calls.
"""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path

from frames import check, DEBIT


WIDTH = dict(range_check=1, range_check96=1, bitwise=5, pedersen=3, poseidon=6,
             ec_op=7, segment_arena=3, add_mod=7, mul_mod=7)


def ceil(a, b):
    return (a + b - 1) // b


def resources(row, n=1, divisor=1):
    result = Counter(n_steps=ceil((row["n_steps"] + row["n_memory_holes"]) * n, divisor))
    for key, value in row["builtin_instance_counter"].items():
        result[key] = ceil(value * n, divisor)
    return result


class Prices:
    def __init__(self, filename, digest):
        raw = Path(filename).read_bytes()
        check(sha256(raw).hexdigest() == digest, "gas constants checksum")
        config = json.loads(raw)
        k = config["os_constants"]
        self.os = config["os_resources"]
        self.rates = config["vm_resource_fee_cost"]
        self.min_version = list(map(int, config["min_sierra_version_for_sierra_gas"].split(".")))
        self.entry = k["entry_point_initial_budget"]["step_gas_cost"] * k["step_gas_cost"]
        self.default = k["default_initial_gas_cost"]["step_gas_cost"] * k["step_gas_cost"]
        self.cost = {}
        base = k["syscall_base_gas_cost"]["step_gas_cost"] * k["step_gas_cost"]
        for name in (*DEBIT, "CallContract", "LibraryCall", "Deploy", "GetBlockHash"):
            row = self.os["execute_syscalls"][name]
            counts = resources(row.get("constant", row))
            gas = (counts["n_steps"] * k["step_gas_cost"]
                   + sum(k["builtin_gas_costs"][key.removesuffix("_builtin")] * value
                         for key, value in counts.items() if key != "n_steps"))
            self.cost[name] = counts, max(gas - base, 0)
        check(all(self.cost[name][1] == debit for name, debit in DEBIT.items()),
              "inconsistent syscall charge")

    def syscall(self, name, args=0):
        counts, charge = self.cost[name]
        if name == "Deploy":
            row = self.os["execute_syscalls"][name]["calldata_factor"]
            counts = counts + resources(row, args)
            charge += 4850 * args  # 8 steps and one Pedersen per constructor word.
        return counts, charge

    def overhead(self, calldata, words):
        row = self.os["execute_txs_inner"]["InvokeFunction"]
        factor = row["calldata_factor"]
        result = resources(row["constant"])
        result.update(resources(factor["resources"], calldata, factor["scaling_factor"]))
        result.update(resources(self.os["compute_os_kzg_commitment_info"], words))
        # execution/execution_utils.rs::poseidon_hash_many_cost
        result.update(n_steps=55*(words//10) + 18*((words % 10)//2) + 3*(words % 2) + 21,
                      poseidon_builtin=words//2 + 1)
        return result

    def vm_gas(self, usage):
        # Maximum primitive charge after aggregating all frames and overhead.
        # Convert the rounded L1 units to L2 with 100 gas/step / (25/10000).
        def cost(key, count):
            rate = self.rates[key] if key == "n_steps" else self.rates["builtins"][key]
            return ceil(count * rate[0], rate[1])
        return 40000 * max(cost(k, v) for k, v in usage.items())


class Charge:
    """One call tree. Keep the fee transfer separate from billable resources."""

    def __init__(self):
        self.vm = Counter()
        self.steps = self.sierra = 0
        self.modes = set()

    def frame(self, steps, holes, builtins, stops, syscalls):
        self.steps += steps
        self.vm.update(n_steps=steps + holes)
        self.vm.update(syscalls)
        for name, (_, offset) in zip(builtins, stops, strict=True):
            count, rem = divmod(offset, WIDTH[name])
            check(not rem, ("misaligned builtin", name, offset))
            if name == "segment_arena":
                check(count > 0, "missing initial arena")
                self.vm["n_steps"] += 10 * (count - 1)
            else:
                self.vm[name + "_builtin"] += count

    def revert(self):
        # Discard execution resources, retain actual VM steps and Sierra gas.
        self.vm = Counter(n_steps=self.steps)


def l2_amount(prices, tx, events, charges, words, allocated):
    calldata = len(tx["calldata"])
    counts = prices.overhead(calldata, words)
    for charge in charges:
        counts.update(charge.vm)
    archival = calldata + len(tx["signature"]) + sum(2*len(k) + len(d) for _, k, d in events)
    return (prices.vm_gas(counts) + sum(c.sierra for c in charges)
            + 5120 * archival + 402000 * allocated)
