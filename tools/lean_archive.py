"""Reconstruct assigned CPU requests for the pinned 100-block mainnet window.

Use local, trusted archives from the separate CVM-216 checkout. The full C CPU
executes each class with hints. This test host supplies the captured top-level
calls, deployment addresses, block context and initial storage. Each transaction
starts at the archived state, including skipped transactions' committed diffs.
Check observed returns, events, storage updates and deployments, or privately
recover a reverted body and compare the reported panic stack and data.

These are fresh witnesses. Gas is a generous test budget, nested invocation
costs are not metered and the EC witness is deterministic. No archived
Blockifier trace, RPC connection, historical witness identity, state root
authentication or transaction validity proof is implied.
"""

import argparse
from collections import Counter, defaultdict
import ctypes as c
from hashlib import sha256
import json
from pathlib import Path
import os
import re
import sys
import tempfile

BASE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(BASE / "bench/contracts"), str(BASE / "tools")]
import frames
from frames import check, checked, hexes, vm
from routes import Invocation, Image, CALLBACK, use_table, new_table, free_table
import casm

# CairoVM/Builtins/EcOp.lean test witness for RandomEcPoint.
PRESET = (
    0x68CAA9509B7C2E90B4D92661CBF7C465471C1E8598C5F989691EEF6653E0F38,
    0x79A8673F498531002FC549E06FF2010FFC0C191CCEB7DA5532ACB95CDCB591,
)
BUILTINS = dict(
    range_check=2,
    range_check96=3,
    bitwise=4,
    pedersen=5,
    poseidon=6,
    ec_op=7,
    segment_arena=9,
    add_mod=11,
    mul_mod=12,
)
PROFILE = "cairo-vm-lean/assigned-cpu/v1"
EXECUTE = "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad"
FAILED = int.from_bytes(b"ENTRYPOINT_FAILED", "big")
CONSTANTS = "10b3e75f1413fb232525a7ee58375bc0e7b867a12828d9574ec84b05d7e3c6d3"

RET = 0x208B7FFF7FFF7FFE


def encode(v):
    return (json.dumps(v, sort_keys=True, separators=(",", ":")) + "\n").encode()


def pair(a, n):
    return [a, (a[0], a[1] + n)]


def as_int(x):
    return int(x, 16)


def panic(call, reason):
    """Check the reported address, class, selector chain and panic words.

    An unwrapped failure returns the last child's exact panic plus a trailer.
    An account can instead wrap it with its own error data.
    """
    fields = re.findall(
        r"contract address: (0x[0-9a-f]+), class hash: (0x[0-9a-f]+), selector: (0x[0-9a-f]+)", reason
    )
    expected = [hexes(row) for row in fields]
    words = hexes(re.findall(r"0x[0-9a-f]+", reason.strip().splitlines()[-1]))

    def key(c):
        return hexes(c[k] for k in ("contract_address", "class_hash", "entry_point_selector"))

    observed = [key(call)]
    while True:
        result = call["result"]
        if not result or result[-1] != hex(FAILED):
            observed.append(key(call))
            break
        if not call["calls"]:
            break
        child = call["calls"][-1]
        if not child["is_reverted"] or result[:-1] != child["result"]:
            break
        observed.append(key(call))
        call = child
    check(observed == expected, "recorded revert stack")
    check(hexes(result) == words, "recorded panic data")


class ArchiveCall(Invocation):
    """The assigned-frame ABI has a felt return FP and a single stop segment."""

    def __init__(self, chain, call, path, phase, gas):
        self.chain, self.call, self.path, self.phase = chain, call, path, phase
        self.address = call["contract_address"]
        self.addr = int(self.address, 16)
        self.recover = phase == "discarded"
        check(not call.get("is_reverted"), "reverted child")
        if call["call_type"] == "CALL":
            check(self.chain.classes[self.address] == call["class_hash"], "class hash")
        self.storage = chain.storage[self.addr]
        self.image = chain.image(call["class_hash"])
        entry = self.image.entries[int(call["entry_point_selector"], 16)]
        self.pc = entry["offset"]
        self.builtins = entry["builtins"]
        self.initial = [[]]
        self.stack = []
        for b in self.builtins:
            if b == "segment_arena":
                self.segment([])
            self.stack.append((self.segment([])[0], 3 if b == "segment_arena" else 0))
        self.cost = self.segment([*frames.PRICES, 3334])
        self.system = self.segment([])
        args = hexes(call["calldata"])
        calldata = self.segment(args)
        self.stop = self.segment([])
        self.stack.extend([gas, self.system, *pair(calldata, len(args)), 0, self.stop])
        self.host = casm.Host(len(self.initial) + 1, None, None)
        self.journal, self.writes, self.events = [], {}, []
        self.error = None
        self.children = 0

    def array(self, values):
        return pair(self.allocate(values), len(values))

    def info(self):
        # The V3 transaction info ABI and validation rounding used by
        # tools/oracle/services.py in the external verification checkout.
        b = self.chain.block
        env = self.chain.tx
        k = self.chain.k
        h, ts, seq = b["block_number"], b["timestamp"], as_int(b["sequencer_address"])
        if self.phase == "validate":
            rounding = k["validate_rounding_consts"]
            h -= h % rounding["validate_block_number_rounding"]
            ts -= ts % rounding["validate_timestamp_rounding"]
            seq = 0
        block = self.allocate([h, ts, seq])
        key = self.call["class_hash"]
        version = as_int(env["version"])
        if key in k["v1_bound_accounts_cairo1"] and as_int(env["tip"]) <= as_int(
            k["v1_bound_accounts_max_tip"]
        ):
            version = 1
        costs = []
        for name, label in [("l1_gas", "L1_GAS"), ("l2_gas", "L2_GAS"), ("l1_data_gas", "L1_DATA")]:
            if name == "l1_data_gas" and key in k["data_gas_accounts"]:
                continue
            bound = env["resource_bounds"][name]
            costs.extend(
                [
                    int.from_bytes(label.encode(), "big"),
                    as_int(bound["max_amount"]),
                    as_int(bound["max_price_per_unit"]),
                ]
            )
        data = [
            version,
            as_int(env["sender_address"]),
            0,
            *self.array(hexes(env["signature"])),
            as_int(self.chain.identity["transaction_hash"]),
            int.from_bytes(b"SN_MAIN", "big"),
            as_int(env["nonce"]),
            *self.array(costs),
            as_int(env["tip"]),
            *self.array(hexes(env["paymaster_data"])),
            0,
            0,
            *self.array(hexes(env["account_deployment_data"])),
            *self.array([]),
        ]
        return self.allocate(
            [
                block,
                self.allocate(data),
                as_int(self.call["caller_address"]),
                self.addr,
                as_int(self.call["entry_point_selector"]),
            ]
        )

    def syscall(self, at):
        check(self.system == at, "system pointer")
        name = self.read(at).to_bytes(32, "big").strip(b"\0").decode()
        gas = self.read(at, 1)
        self.chain.syscalls[name] += 1
        if name in ("StorageRead", "StorageWrite", "EmitEvent"):
            if name == "StorageWrite":
                check(self.read(at, 3) in self.storage, "unopened write")
            frames.Frame.syscall(self, at)
            if name == "EmitEvent":
                self.chain.events.append((self.addr, *self.events[-1]))
            return
        if name == "GetExecutionInfo":
            size = 2
            result = [gas - frames.DEBIT[name], 0, self.info()]
        elif name == "GetBlockHash":
            size = 3
            which = self.read(at, 2)
            check(which + 10 <= self.chain.block["block_number"], "block too new")
            result = [gas, 0, self.chain.storage[1][which]]
        else:
            check(name in ("Deploy", "LibraryCall", "CallContract"), name)
            size, result = self.invoke_child(name, at, gas)
        for i, x in enumerate(result, size):
            self.write(frames.add(at, i), x)
        self.system = frames.add(at, size + len(result))

    def invoke_child(self, name, at, gas):
        if self.recover:
            check(name == "CallContract", "unexpected nested revert syscall")
            child_addr = hex(self.read(at, 2))
            args = self.span(self.read(at, 4), self.read(at, 5))
            child = dict(
                contract_address=child_addr,
                caller_address=self.address,
                entry_point_selector=hex(self.read(at, 3)),
                calldata=list(map(hex, args)),
                class_hash=self.chain.classes[child_addr],
                calls=[],
                call_type="CALL",
                entry_point_type="EXTERNAL",
            )
            self.call["calls"].append(child)
        else:
            child = self.call["calls"][self.children]
        path = f"{self.path}.children[{self.children}]"
        self.children += 1
        owner = child["contract_address"]
        delegate, deploy = name == "LibraryCall", name == "Deploy"
        check(child["call_type"] == ("DELEGATE" if delegate else "CALL"), "child type")
        check(
            child["caller_address"] == (self.call["caller_address"] if delegate else self.address),
            "child caller",
        )
        check(self.span(self.read(at, 4), self.read(at, 5)) == hexes(child["calldata"]), "child args")
        check(
            self.read(at, 2) == as_int(child["class_hash"] if delegate or deploy else owner),
            "child target",
        )
        if deploy:
            check(self.chain.classes[owner] == "0x0", "duplicate deployment")
            self.chain.classes[owner] = child["class_hash"]
            self.chain.deployments[owner] = child["class_hash"]
        else:
            check(self.read(at, 3) == as_int(child["entry_point_selector"]), "child selector")
            if delegate:
                check(owner == self.address, "library owner")
        if self.recover:
            # Do not replace the dictionaries themselves, as the active
            # caller can still hold a reference to its own storage.
            before = {a: d.copy() for a, d in self.chain.storage.items()}
            event_count = len(self.chain.events)
        out, left = ArchiveCall(self.chain, child, path, self.phase, gas).execute()
        if self.recover and child["is_reverted"]:
            for a, d in self.chain.storage.items():
                d.clear()
                d.update(before.get(a, {}))
            del self.chain.events[event_count:]
            out = out + [FAILED]
        result = (
            [left, int(child["is_reverted"])] + ([as_int(owner)] if deploy else []) + self.array(out)
        )
        return (7 if deploy else 6), result

    def execute(self):
        n = len(self.stack)
        # The largest frame in this capture uses over 750 segments.
        limits = [self.image.length + 1, 131072] + [32768] * (len(self.initial) - 1)
        limits += [512] * (1024 - len(limits))
        self.v = vm.new(self.image.program, (vm.Word * len(limits))(*limits), len(limits), 0)
        check(self.v, "VM allocation")
        # The callback completes children first. The wire protocol expects
        # each parent before its children.
        slot = len(self.chain.output)
        self.chain.output.append(None)
        try:
            use_table(self.v, self.chain.table)
            vm.require_v4(self.v, True)
            if "segment_arena" in self.builtins:
                checked(casm.dict_reserve(self.v, 4096, 16384))
            if "mul_mod" in self.builtins:
                checked(casm.circuit_reserve(self.v, 16384))
            checked(casm.points(self.v, self.chain.witness, 128))
            for i, b in enumerate(self.builtins):
                checked(frames.attach(self.v, self.stack[i][0], BUILTINS[b]))
            self.write((0, self.image.length), self.cost)
            vm.load(self.initial, self.v)
            for i, v in enumerate(self.stack):
                self.write((1, i), v)
            vm.start(self.v, vm.Regs(vm.Addr(0, self.pc), n, n))
            callback = CALLBACK(self.dispatch)
            self.host.syscall = c.cast(callback, vm.Ptr)
            stop = vm.Addr(*self.stop)
            done = vm.Word()
            rc = casm.run(
                self.v,
                self.image.hints,
                c.byref(self.host),
                100000,
                c.byref(stop),
                None,
                c.byref(done),
                True,
            )
            if self.error:
                raise self.error
            checked(rc)
            regs = vm.regs(self.v)
            check(regs.row() == [*self.stop, vm.size(self.v, 1), 0], "terminal registers")
            end = (1, regs.ap)
            check(
                self.read(end, -4) == self.system and self.system[1] == vm.size(self.v, self.system[0]),
                "system stop",
            )
            output = self.span(self.read(end, -2), self.read(end, -1))
            failed = self.read(end, -3)
            check(failed in (0, 1), "invalid return flag")
            if self.recover:
                self.call.update(is_reverted=bool(failed), result=list(map(hex, output)))
            else:
                check(failed == 0, ("reverted", output[:3]))
                check(output == hexes(self.call["result"]), "output mismatch")
            check(self.children == len(self.call["calls"]), "child count")
            if not self.recover:
                check(
                    self.events == [(hexes(e["keys"]), hexes(e["data"])) for e in self.call["events"]],
                    "events",
                )
            for i, b in enumerate(self.builtins):
                cutoff = vm.Addr()
                checked(frames.validate(self.v, self.stack[i][0], c.byref(cutoff)))
                check(
                    self.read(end, i - len(self.builtins) - 5) == (cutoff.seg, cutoff.off),
                    "builtin stop",
                )
            self.chain.steps += done.value
            self.chain.output[slot] = self.chain.capture(self)
            return output, self.read(end, -5)
        except Exception as e:
            raise ValueError(f"{self.path} at {vm.regs(self.v).row()}") from e
        finally:
            vm.free(self.v)


class Archive:
    def __init__(self, path, constants, output, recover):
        self.recover = recover
        raw = Path(constants).read_bytes()
        check(sha256(raw).hexdigest() == CONSTANTS, "constants checksum")
        self.k = json.loads(raw)["os_constants"]
        self.modern = frames.read_archive(path, "modern")
        self.anchor = frames.read_archive(path, "execution")
        self.classes = {a: v for t, a, k, v in self.anchor["reads"] if t == "H"}
        self.state = {
            (as_int(a), as_int(k)): as_int(v) for t, a, k, v in self.anchor["reads"] if t == "S"
        }
        self.images = {}
        self.index = {}
        self.fd = output
        self.steps = 0
        self.syscalls = Counter()
        self.table = new_table()
        check(self.table, "Pedersen table")
        self.witness = (vm.Felt * 256)(*(vm.Felt.parse(str(x)) for x in PRESET * 128))

    def close(self):
        free_table(self.table)
        for img in self.images.values():
            img.close()

    def image(self, key):
        if key not in self.images:
            self.images[key] = Image.from_archive(self.anchor["classes"][key]["class"])
        return self.images[key]

    def capture(self, f):
        def read(s, i):
            value = vm.read(f.v, vm.Addr(s, i))
            if value.kind == 1:
                return int(value.v.f)
            if value.kind == 2:
                return [value.v.p.seg, value.v.p.off]
            return None

        segments = [[RET, list(f.cost)]] + [
            [read(s, i) for i in range(vm.size(f.v, s))] for s in range(1, f.host.next_segment)
        ]
        check(sum(map(len, segments)) <= 131072, "too many assigned cells")
        call = f.call
        n = len(f.stack)
        return dict(
            self.identity,
            profile=PROFILE,
            path=f.path,
            class_hash=call["class_hash"],
            owner=f.address,
            entry_point_type=call["entry_point_type"],
            selector=call["entry_point_selector"],
            builtins=f.builtins,
            initial=[0, f.pc, n, n],
            stop_pc=list(f.stop),
            segments=segments,
        )

    def publish(self):
        for frame in self.output:
            key = frame["class_hash"]
            if key not in self.index:
                idx = len(self.index)
                line = encode(
                    dict(
                        image=idx,
                        profile=PROFILE,
                        class_hash=key,
                        words=hexes(self.images[key].casm["bytecode"]),
                    )
                )
                self.fd.write(line)
                self.index[key] = idx, sha256(line).hexdigest()
            image, digest = self.index[key]
            self.fd.write(encode(dict(frame, image=image, image_sha256=digest)))

    def transaction(self, index, trace):
        root = trace["trace_root"]
        h = self.block["block_number"]
        self.identity = dict(block=h, transaction=index, transaction_hash=trace["transaction_hash"])
        record = self.block["transactions"][index]
        self.tx = record["transaction"]
        receipt = record["receipt"]
        check(trace["transaction_hash"] == receipt["transaction_hash"], "receipt identity")
        check(
            self.tx["version"] == "0x3"
            and self.tx["nonce_data_availability_mode"] == "L1"
            and self.tx["fee_data_availability_mode"] == "L1",
            "envelope version or DA mode",
        )
        self.storage = defaultdict(dict)
        for (a, k), v in self.state.items():
            self.storage[a][k] = v
        self.output = []
        self.deployments = {}
        self.events = []
        if self.recover:
            sender = self.tx["sender_address"]
            call = dict(
                contract_address=sender,
                caller_address="0x0",
                entry_point_selector=EXECUTE,
                calldata=self.tx["calldata"],
                class_hash=self.classes[sender],
                calls=[],
                call_type="CALL",
                entry_point_type="EXTERNAL",
            )
            ArchiveCall(
                self, call, f"block[{h}].transactions[{index}].discarded", "discarded", frames.GAS
            ).execute()
            check(call["is_reverted"], "expected reverted transaction")
            reason = root["execute_invocation"]["revert_reason"]
            check(receipt["revert_reason"] == reason, "receipt reason")
            panic(call, reason)
            self.publish()
            return len(self.output)
        for phase, key in [("validate", "validate"), ("execute", "execute"), ("fee", "fee_transfer")]:
            call = root[key + "_invocation"]
            if "revert_reason" in call:
                continue
            ArchiveCall(
                self, call, f"block[{h}].transactions[{index}].{phase}", phase, frames.GAS
            ).execute()
        diff = root["state_diff"]
        expected = {}
        frames.update(diff, expected)
        computed = {
            (a, k): v
            for a, data in self.storage.items()
            for k, v in data.items()
            if self.state[a, k] != v
        }
        check(expected == computed, "tx state")
        check(
            self.deployments == {d["address"]: d["class_hash"] for d in diff["deployed_contracts"]},
            "deployments",
        )
        check(
            self.events
            == [
                (as_int(e["from_address"]), hexes(e["keys"]), hexes(e["data"]))
                for e in receipt["events"]
            ],
            "tx events",
        )
        self.publish()
        return len(self.output)

    def sweep(self, block, index):
        hashes = self.modern["history.json"]["hashes"].copy()
        count = total = 0
        for h in range(20061000, (block or 20061099) + 1):
            b = self.modern[f"{h}.json"]
            self.block = b["block"]
            hashes[str(h)] = self.block["block_hash"]
            self.state[1, h - 10] = as_int(hashes[str(h - 10)])
            for i, t in enumerate(b["traces"]):
                selected = (block is None or h == block) and (index is None or i == index)
                if selected and (
                    not self.recover or "revert_reason" in t["trace_root"]["execute_invocation"]
                ):
                    total += self.transaction(i, t)
                    count += 1
                # Never commit an attempted private write. Use only the observed
                # state transition to set up the next transaction.
                diff = t["trace_root"]["state_diff"]
                frames.update(diff, self.state)
                for d in diff["deployed_contracts"]:
                    self.classes[d["address"]] = d["class_hash"]
        check(count, "no matching transactions")
        if block is None:
            expected = (95, 28, 497, 484793) if self.recover else (374, 73, 3340, 3629063)
            check(
                (count, len(self.index), total, self.steps) == expected, "incomplete 100-block coverage"
            )
        return dict(
            transactions=count,
            images=len(self.index),
            frames=total,
            steps=self.steps,
            syscalls=self.syscalls,
            profile=PROFILE,
            source="reconstructed discarded" if self.recover else "reconstructed visible",
        )


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixtures", type=Path, help="CVM-216 tools/oracle/fixtures")
    p.add_argument(
        "--constants",
        type=Path,
        required=True,
        help="pinned blockifier_versioned_constants_0_14_4.json",
    )
    p.add_argument("--output", type=Path, required=True, help="new assigned request JSONL")
    p.add_argument("--discarded", action="store_true", help="recover private failed attempts only")
    p.add_argument("--block", type=int)
    p.add_argument("--transaction", type=int, help="zero-based index in --block")
    args = p.parse_args()
    if args.transaction is not None and args.block is None:
        p.error("--transaction requires --block")
    if args.block is not None and not 20061000 <= args.block <= 20061099:
        p.error("block outside mainnet capture")
    if os.path.lexists(args.output):
        p.error("choose a new output path")
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        target = Path(tmp) / "requests"
        with target.open("xb") as dst:
            chain = Archive(args.fixtures, args.constants, dst, args.discarded)
            try:
                report = chain.sweep(args.block, args.transaction)
            finally:
                chain.close()
        os.link(target, args.output)
    print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
    main()
