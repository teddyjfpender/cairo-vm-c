"""Run captured Invoke V3 envelopes through two live, isolated VM overlays.

Trusted, pinned offline fixtures only. No assigned memory, instruction counts,
call trees, nested return values or expected writes enter either execution.
Both use the same bounded Python syscall policy, the versioned gas schedule
and fixed public EC witnesses. Both derive all three resource quantities.
This measures native execution between syscalls, not Blockifier or consensus.
"""
import argparse
from collections import Counter, defaultdict
from contextlib import ExitStack, closing
import ctypes as c
from hashlib import sha256
import json
import os
from pathlib import Path
import select
import statistics
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "bench/contracts"), str(ROOT / "tools")]
import casm
import envelope
import frames
import lean_archive as archive
import native
import window_roots
from window_gas import Charge, Prices, l2_amount
from frames import check, checked, hexes, vm
from routes import CALLBACK, hash_pair, selector, balance_slot

reset = vm.bind("reset", None, vm.Ptr)
use_curve = vm.bind("use_curve", None, vm.Ptr, vm.Ptr, vm.Ptr)
SIZING = {"GetExecutionInfo": 2, "StorageRead": 4, "StorageWrite": 5, "EmitEvent": 6,
          "CallContract": 6, "LibraryCall": 6, "Deploy": 7, "GetBlockHash": 3}


class NativeClock:
    """Optional measurement at the native call and callback boundaries."""
    def __init__(self):
        path = ROOT / "build/window-clock.so"
        self.digest = sha256(path.read_bytes()).hexdigest()
        self.run = c.CDLL(str(path)).window_time
        self.run.argtypes = [*casm.run.argtypes[:5], c.POINTER(vm.Word), c.POINTER(vm.Word)]
        self.run.restype = c.c_int

    def label(self, report):
        report["profile"] += "-native-clock"
        report["clock_sha256"] = self.digest
        report["boundary"] = "inside C and Rust, excluding each complete syscall callback"


meter = c.CDLL(str(ROOT / "build/window-meter.so")).window_holes
meter.argtypes = [vm.Ptr, vm.Regs, vm.Word, c.POINTER(vm.Word), vm.Word, c.POINTER(vm.Word)]
meter.restype = c.c_int


def prepayment_gas(block, sender, parent, pending, deployments, prices, tx, events, charges):
    """Blockifier 0.14.4, Invoke V3, all resources, BLOB DA, no L1 messages.

    The caller has executed validation and committed or rolled back execution.
    The fee transfer has not yet touched the ledger. Count only net changes.
    """
    check(block["starknet_version"] == "0.14.4" and block["l1_da_mode"] == "BLOB",
          "unsupported prepayment profile")
    updates = {key for key, value in pending.items() if parent[key] != value}
    allocated = sum(parent[key] == 0 for key in updates)
    owners = {sender, *(a for a, _ in updates), *(int(a, 16) for a in deployments)}
    # Fee-token modification and the sequencer's credit are amortized over a
    # block. Charge the payer's low balance slot once, even if already written.
    owners.discard(envelope.STRK)
    updates.add((envelope.STRK, balance_slot(sender)))
    words = 2 * (len(owners) + len(updates)) + len(deployments)
    # A blob holds 2^12 felts for 2^17 gas. Each fresh storage key also
    # incurs the versioned allocation_cost.blob_cost.l1_data_gas (32).
    # Invoke V3 in All mode puts computation and archival data in L2.
    # The syscall allowlist excludes outbound messages and L1 handlers.
    l2 = l2_amount(prices, tx, events, charges, words, allocated)
    return dict(l1_gas=0, l1_data_gas=32 * words + 32 * allocated, l2_gas=l2)


def check_prepayment(gas, receipt, trace):
    check(not receipt["messages_sent"], "message outside supported profile")
    check(gas == receipt["execution_resources"] == trace["execution_resources"],
          "prepayment resource mismatch")


def hash_array(data):
    current = vm.Felt()
    for value in [*data, len(data)]:
        pair = (vm.Felt * 2)(current, vm.Felt.parse(str(value)))
        check(hash_pair(c.byref(current), pair), "deployment hash")
    return int(current)


def deploy_address(sender, salt, code, args):
    return hash_array([int.from_bytes(b"STARKNET_CONTRACT_ADDRESS", "big"), sender, salt,
                       code, hash_array(args)]) % ((1 << 251) - 256)


def compare(observed, expected, path):
    for i, (a, b) in enumerate(zip(observed, expected)):
        check(a == b, (path, "first difference", i, a, b))
    check(len(observed) == len(expected), (path, "length", len(observed), len(expected)))


def check_tree(observed, expected, path):
    check(observed["execution_resources"] == expected["execution_resources"],
          (path, "call resources", observed["execution_resources"], expected["execution_resources"]))
    matched = 1
    for key in ("contract_address", "class_hash", "entry_point_selector", "caller_address",
                "calldata", "entry_point_type", "call_type", "is_reverted", "result"):
        check(observed[key] == expected[key], (path, key, observed[key], expected[key]))
    compare(observed["events"], [(hexes(e["keys"]), hexes(e["data"]))
                                 for e in expected["events"]], path + ".events")
    check(len(observed["calls"]) == len(expected["calls"]), (path, "child count"))
    for i, (actual, wanted) in enumerate(zip(observed["calls"], expected["calls"])):
        matched += check_tree(actual, wanted, f"{path}.children[{i}]")
    return matched


class Call(archive.ArchiveCall):
    """Only a live syscall can create a child frame. Record attempts before rollback."""

    def syscall(self, at):
        name = self.read(at).to_bytes(32, "big").lstrip(b"\0").decode("ascii")
        request = [self.read(at, i) for i in range(SIZING[name])]
        self.chain.log.append(("request", self.path, self.regs(), at, name, request))
        check(self.system == at, "system pointer")
        argc = len(self.span(request[4], request[5])) if name == "Deploy" else 0
        usage, debit = self.chain.prices.syscall(name, argc)
        self.usage.update(usage)
        check(request[1] >= debit, (self.path, name, "out of syscall gas"))
        if name in frames.DEBIT:
            super().syscall(at)
        else:
            self.chain.syscalls[name] += 1
            gas = request[1] - debit
            if name == "GetBlockHash":
                which = request[2]
                check(which + 10 <= self.chain.block["block_number"], "block too new")
                answer = [gas, 0, self.chain.storage[1][which]]
            else:
                _, answer = self.invoke_child(name, at, gas)
            for i, x in enumerate(answer, len(request)):
                self.write(frames.add(at, i), x)
            self.system = frames.add(at, len(request) + len(answer))
        reply = [self.read(at, i) for i in range(len(request), self.system[1] - at[1])]
        self.chain.log.append(("response", self.path, reply))
        if name == "StorageWrite" and reply[1] == 0:
            self.chain.log.append(("write", self.addr, request[3], request[4]))
            self.chain.undo[self.addr, request[3]] = request[4]
        if name == "EmitEvent":
            self.chain.log.append(("event", self.chain.events[-1]))

    def invoke_child(self, name, at, gas):
        check(self.phase != "validate", "unexpected external call during validation")
        delegate, deploy = name == "LibraryCall", name == "Deploy"
        target, key = self.read(at, 2), self.read(at, 3)
        args = self.span(self.read(at, 4), self.read(at, 5))
        owner = self.addr if delegate else target
        caller = int(self.call["caller_address"], 16) if delegate else self.addr
        if deploy:
            zero = self.read(at, 6)
            check(zero in (0, 1), "invalid deploy_from_zero")
            owner = deploy_address(0 if zero else self.addr, key, target, args)
            check(self.chain.classes[hex(owner)] == "0x0", "duplicate deployment")
            self.chain.classes[hex(owner)] = hex(target)
            self.chain.deployments[hex(owner)] = hex(target)
            key = selector("constructor")
        code = hex(target) if delegate else self.chain.classes[hex(owner)]
        child = make_call(caller, owner, key, code, args, delegate, deploy)
        path = f"{self.path}.children[{len(self.call['calls'])}]"
        self.call["calls"].append(child)
        result, left = self.chain.invoke(child, path, self.phase, gas, self.sierra)
        failed = child["is_reverted"]
        check(not (deploy and failed), "unsupported failed constructor")
        if failed:
            result = [*result, archive.FAILED]
        return (7 if deploy else 6), [left, int(failed), *([owner] if deploy else []),
                                    *self.array(result)]


class CCall(Call):
    def allocate(self, values=()):
        self.chain.log.append(("allocate", self.path, self.host.next_segment, values))
        self.readonly.append((self.host.next_segment, len(values)))
        return super().allocate(values)

    def dispatch(self, *args):
        start = time.thread_time_ns()
        try:
            return super().dispatch(*args)
        finally:
            self.excluded += time.thread_time_ns() - start

    def regs(self):
        return vm.regs(self.v).row()

    def create(self):
        limits = [self.image.length + 1, 131072] + [32768] * (len(self.initial) - 1)
        limits += [512] * (1024 - len(limits))
        v = vm.new(self.image.program, (vm.Word * len(limits))(*limits), len(limits), 0)
        check(v, "VM allocation failed")
        try:
            native.use_table(v, self.chain.table)
            native.use_cache(v, self.chain.cache)
            use_curve(v, self.chain.curve, None)
            vm.require_v4(v, True)
            if "segment_arena" in self.builtins:
                checked(casm.dict_reserve(v, 4096, 16384))
            if "mul_mod" in self.builtins:
                checked(casm.circuit_reserve(v, 16384))
            checked(casm.points(v, self.chain.witness, 128))
            for ptr, name in zip(self.stack, self.builtins):
                checked(frames.attach(v, ptr[0], archive.BUILTINS[name]))
            return v
        except BaseException:
            vm.free(v)
            raise

    def execute(self):
        pool = self.chain.pool[self.image, tuple(self.builtins)]
        self.v = pool.pop() if pool else self.create()
        try:
            reset(self.v)
            self.write((0, self.image.length), self.cost)
            vm.load(self.initial, self.v)
            for i, item in enumerate(self.stack):
                self.write((1, i), item)
            n = len(self.stack)
            initial = vm.Regs(vm.Addr(0, self.pc), n, n)
            self.readonly = [(self.cost[0], len(self.initial[self.cost[0]-1])),
                             (self.stack[-4][0], len(self.call["calldata"]))]
            vm.start(self.v, initial)
            callback = CALLBACK(self.dispatch)
            self.host.syscall = c.cast(callback, vm.Ptr)
            done, stop = vm.Word(), vm.Addr(*self.stop)
            self.excluded = 0
            clock = getattr(self.chain, "native_clock", None)
            if clock is None:
                start = time.thread_time_ns()
                rc = casm.run(self.v, self.image.hints, c.byref(self.host), 100000, c.byref(stop),
                              None, c.byref(done), True)
                self.chain.ns += time.thread_time_ns() - start - self.excluded
            else:
                ns = vm.Word()
                rc = clock.run(self.v, self.image.hints, c.byref(self.host), 100000,
                               c.byref(stop), c.byref(done), c.byref(ns))
                self.chain.ns += ns.value
            if self.error:
                raise self.error
            checked(rc)
            regs = self.regs()
            check(regs == [*self.stop, vm.size(self.v, 1), 0], (self.path, "terminal registers"))
            end = (1, regs[2])
            check(self.read(end, -4) == self.system and
                  self.system[1] == vm.size(self.v, self.system[0]), "system stop")
            stops = []
            for i, ptr in enumerate(self.stack[:-6]):
                cutoff = vm.Addr()
                checked(frames.validate(self.v, ptr[0], c.byref(cutoff)))
                stops.append((cutoff.seg, cutoff.off))
                check(self.read(end, i - len(self.builtins) - 5) == stops[-1], "builtin stop")
            holes = vm.Word()
            for seg, size in self.readonly:
                check(vm.size(self.v, seg) == size, (self.path, "read-only segment extended", seg))
            readonly = (vm.Word * len(self.readonly))(*(seg for seg, _ in self.readonly))
            checked(meter(self.v, initial, done.value, readonly, len(readonly), c.byref(holes)))
            self.holes = holes.value
            return (self.span(self.read(end, -2), self.read(end, -1)), self.read(end, -5),
                    self.read(end, -3), done.value, regs, stops)
        finally:
            pool.append(self.v)


def make_call(caller, owner, entry, code, args, delegate=False, deploy=False):
    return dict(contract_address=hex(owner), caller_address=hex(caller), class_hash=code,
                entry_point_selector=hex(entry), calldata=list(map(hex, args)), calls=[],
                call_type="DELEGATE" if delegate else "CALL",
                entry_point_type="CONSTRUCTOR" if deploy else "EXTERNAL")


class Window(archive.Archive):
    def __init__(self, path, constants, reuse, peer=None):
        super().__init__(path, constants, None, False)
        self.prices = Prices(constants, archive.CONSTANTS)
        self.peer = peer
        self.cache = native.cache_new(512) if reuse else None
        self.curve = native.curve_new()
        self.pool = defaultdict(list)
        self.call_type = RustCall if peer else CCall
        check(self.curve and (not reuse or self.cache), "table allocation")
        self.initial = self.state.copy(), self.classes.copy()
        self.nonces = {a: int(v, 16) for t, a, _, v in self.anchor["reads"] if t == "N"}

    def close(self):
        for group in self.pool.values():
            for v in group:
                vm.free(v)
        native.cache_free(self.cache)
        native.curve_free(self.curve)
        super().close()

    def invoke(self, call, path, phase, gas, parent_sierra=True):
        # A CairoSteps ancestor forces every descendant into VM mode.
        version = self.anchor["classes"][call["class_hash"]]["version"]
        sierra = parent_sierra and version >= self.prices.min_version
        initial = gas if sierra else self.prices.default
        check(initial >= self.prices.entry, (path, "insufficient entry gas"))
        raw = initial - self.prices.entry
        self.log.append(("enter", path, call["caller_address"], call["contract_address"],
                         call["class_hash"], call["entry_point_selector"], call["calldata"], raw, sierra))
        # Only execute can revert in this profile. Keep active storage references intact.
        if phase == "execute":
            before = self.undo.copy(), len(self.events), self.deployments.copy()
        start_vm, start_events = self.charge.vm.copy(), len(self.events)
        frame = self.call_type(self, call, path, phase, raw)
        frame.sierra, frame.usage = sierra, Counter()
        out, left, failed, steps, regs, stops = frame.execute()
        # CASM can refund the caller-paid 10,000 entry charge on either outcome.
        check(failed in (0, 1) and 0 <= left <= initial, (path, "invalid return"))
        self.charge.modes.add("sierra" if sierra else "steps")
        if not sierra:
            self.charge.frame(steps, frame.holes, frame.builtins, stops, frame.usage)
        # ExecutionSummary::to_partial_gas_vector covers this subtree's VM
        # counters, Sierra gas, and events. No tx overhead or state charges.
        usage = self.charge.vm - start_vm
        l2 = self.prices.vm_gas(usage) if usage else 0
        if sierra:
            l2 += initial - left
        l2 += 5120 * sum(2*len(k) + len(d) for _, k, d in self.events[start_events:])
        call["execution_resources"] = dict(l1_gas=0, l2_gas=l2)
        self.steps += steps
        self.count += 1
        call.update(is_reverted=bool(failed), result=list(map(hex, out)), events=frame.events)
        self.log.append(("return", path, out, left, failed, steps, regs, stops, frame.holes))
        if failed:
            check(phase == "execute", (path, "unexpected failure"))
            writes, events, deployments = before
            for a, k in self.undo.keys() - writes.keys():
                self.storage[a][k] = self.state[a, k]
            for (a, k), value in writes.items():
                self.storage[a][k] = value
            self.undo = writes
            del self.events[events:]
            for k in self.deployments.keys() - deployments.keys():
                self.classes[k] = "0x0"
            self.deployments = deployments
            self.log.append(("rollback", path))
        return out, left if sierra else gas

    def run_transaction(self, data, i):
        h = self.block["block_number"]
        path = f"block[{h}].transactions[{i}]"
        record = self.block["transactions"][i]
        self.tx = tx = record["transaction"]
        receipt = record["receipt"]
        sender = tx["sender_address"]
        check(self.nonce[sender] == int(tx["nonce"], 16), (path, "nonce"))
        self.identity = dict(transaction_hash=hex(envelope.invoke_hash(tx)))
        self.log, self.events, self.deployments, self.undo = [], [], {}, {}
        addr = int(sender, 16)
        args = hexes(tx["calldata"])
        calls = [make_call(0, addr, selector(method), self.classes[sender], args)
                 for method in ("__validate__", "__execute__")]
        token = envelope.STRK
        phases = ("validate", "execute", "fee_transfer")
        charges = []
        remaining = int(tx["resource_bounds"]["l2_gas"]["max_amount"], 16)
        for phase, call in zip(phases[:2], calls, strict=True):
            frames_before, steps_before = self.count, self.steps
            self.charge = Charge()
            charges.append(self.charge)
            gas = min(remaining, self.k[phase + "_max_sierra_gas"])
            _, left = self.invoke(call, path + "." + phase, phase, gas)
            self.charge.sierra = gas - left
            remaining -= self.charge.sierra
            if phase == "validate":
                self.nonce[sender] += 1
            if call["is_reverted"]:
                self.charge.revert()
                self.totals.update(reverts=1, discarded=self.count - frames_before,
                                   discarded_steps=self.steps - steps_before)

        modes = set.union(*(charge.modes for charge in charges))
        self.modes["mixed" if len(modes) > 1 else modes.pop()] += 1
        gas = prepayment_gas(self.block, addr, self.state, self.undo, self.deployments,
                             self.prices, tx, self.events, charges)
        amount = envelope.fee_amount(self.block, tx, gas)
        self.priced.append(gas)
        calls.append(make_call(addr, token, selector("transfer"), self.classes[hex(token)],
                               [int(self.block["sequencer_address"], 16), amount, 0]))
        self.charge = Charge()  # Only its RPC estimate is checked. Never add to charged resources.
        self.invoke(calls[-1], path + ".fee_transfer", "fee_transfer", self.prices.default)

        # Read expected effects only after all three live calls have completed.
        trace = data["traces"][i]["trace_root"]
        check_prepayment(gas, receipt, trace)
        envelope.verify(data, i)
        for phase, call in zip(phases, calls):
            expected = trace[phase + "_invocation"]
            check(call["is_reverted"] == ("revert_reason" in expected), (path, phase, "outcome"))
            if call["is_reverted"]:
                check(expected["revert_reason"] == receipt["revert_reason"], (path, "reason"))
                archive.panic(call, receipt["revert_reason"])
            else:
                self.visible += check_tree(call, expected, path + "." + phase)
        diff = trace["state_diff"]
        expected = {}
        frames.update(diff, expected)
        changed = {k: v for k, v in self.undo.items() if self.state[k] != v}
        actual = {(a, k): v for a, storage in self.storage.items() for k, v in storage.items()
                  if self.state[a, k] != v}
        check(changed == actual == expected, (path, "storage diff"))
        self.state.update(changed)
        self.deltas.append(dict(storage=changed, nonces={sender: self.nonce[sender]},
                                deployed=self.deployments))
        check(diff["nonces"] == [dict(contract_address=sender, nonce=hex(self.nonce[sender]))],
              (path, "nonce diff"))
        check(self.deployments == {d["address"]: d["class_hash"] for d in diff["deployed_contracts"]},
              (path, "deployments"))
        compare(self.events, [(int(e["from_address"], 16), hexes(e["keys"]), hexes(e["data"]))
                              for e in receipt["events"]], path + ".events")
        self.totals.update(events=len(self.events), transactions=1, deployments=len(self.deployments))
        return self.log

    def sweep(self):
        self.state, self.classes = [x.copy() for x in self.initial]
        self.nonce = self.nonces.copy()
        self.storage = defaultdict(dict)
        for (a, k), v in self.state.items():
            self.storage[a][k] = v
        self.totals = Counter()
        self.priced = []
        self.modes = Counter()
        self.count = self.steps = self.visible = 0
        self.syscalls.clear()
        hashes = self.modern["history.json"]["hashes"].copy()
        for h in range(20061000, 20061100):
            data = self.modern[f"{h}.json"]
            self.block = data["block"]
            hashes[str(h)] = self.block["block_hash"]
            self.storage[1][h-10] = self.state[1, h-10] = int(hashes[str(h-10)], 16)
            if self.cache:
                native.cache_clear(self.cache)
            if self.peer:
                self.peer.block(h, bool(self.cache))
            self.ns = 0
            start, count = self.steps, self.count
            records = self.block["transactions"]
            check(self.block["block_number"] == h and len(records) == self.block["transaction_count"]
                  == len(data["traces"]), (h, "block manifest"))
            self.deltas = []
            logs = [self.run_transaction(data, i) for i in range(len(records))]
            check(self.ns > 0, (h, "empty timer"))
            if self.peer:
                stats = self.peer.finish(h)
            elif self.cache:
                hits, misses = vm.Word(), vm.Word()
                native.cache_stats(self.cache, hits, misses)
                stats = dict(entries=512, hits=hits.value, misses=misses.value)
            else:
                stats = None
            if self.cache:
                check(stats and stats["entries"] == 512 and stats["misses"] > 0,
                      (h, "unused cache", stats))
                if self.peer:
                    check(512 * 112 <= stats["bytes"] <= 65536 and
                          0 <= stats["replacements"] < stats["misses"] and
                          stats["misses"] - stats["replacements"] <= 512,
                          (h, "invalid cache", stats))
            else:
                check(stats is None, (h, "unexpected cache"))
            yield h, self.steps - start, self.count - count, self.ns, logs, stats
        self.totals.update(steps=self.steps, frames=self.count, syscalls=sum(self.syscalls.values()))
        check(self.totals == dict(steps=4113856, frames=3837, discarded=497, discarded_steps=484793,
                                  reverts=95, transactions=374, events=1525, deployments=4,
                                  syscalls=28468), ("incomplete coverage", self.totals))


def encode(value):
    return value if isinstance(value, tuple) else str(value)


def decode(value):
    return tuple(value) if isinstance(value, list) else int(value)


class RustCall(Call):
    """View just the suspended Rust syscall and the fresh segments the host owns."""

    def regs(self):
        return self.registers

    def read(self, at, delta=0):
        return self.cells[frames.add(at, delta)]

    def write(self, at, value):
        check(at not in self.cells, "overwriting Rust request")
        self.cells[at] = value

    def allocate(self, values=()):
        at = self.host.next_segment, 0
        self.host.next_segment += 1
        self.chain.log.append(("allocate", self.path, at[0], values))
        self.allocated.append(list(map(encode, values)))
        return at

    def execute(self):
        peer = self.chain.peer
        code = self.call["class_hash"]
        segments = [list(map(encode, self.stack))]
        segments.extend([[x["felt"] for x in segment] for segment in self.initial[1:]])
        message = {"class": code, "segments": segments, "builtins": self.builtins,
                   "cost": self.cost, "system": self.system, "stop": self.stop, "pc": self.pc}
        if code not in peer.images:
            message["image"] = {key: self.image.casm[key] for key in ("bytecode", "hints")}
            peer.images.add(code)
        peer.send(message)
        while True:
            data = peer.receive(self.path)
            if "request" not in data:
                break
            self.registers = data["regs"]
            self.host.next_segment = data["next"]
            self.allocated = []
            at = tuple(data["system"])
            request = list(map(decode, data["request"]))
            self.cells = {frames.add(at, i): value for i, value in enumerate(request)}
            for offset, words in zip([4, 2], reversed(data["spans"])):
                start, end = request[offset:offset+2]
                check(frames.add(start, len(words)) == end, (self.path, "bad Rust span"))
                for j, word in enumerate(words):
                    check(self.cells.setdefault(frames.add(start, j), int(word)) == int(word),
                          "conflicting Rust cells")
            self.syscall(at)
            reply = [encode(self.read(at, i)) for i in range(len(request), self.system[1] - at[1])]
            peer.send({"response": reply, "allocate": self.allocated})
        self.holes = vm.natural(data["holes"])
        self.chain.ns += data["ns"]
        return (list(map(int, data["output"])), int(data["gas"]), int(data["failed"]),
                data["steps"], data["regs"], list(map(tuple, data["stops"])))


class Peer:
    def __init__(self, binary):
        self.images = set()
        self.child = subprocess.Popen([binary, "--window"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def send(self, message):
        self.child.stdin.write(json.dumps(message, separators=(",", ":")).encode() + b"\n")
        self.child.stdin.flush()

    def receive(self, path):
        line = self.child.stdout.readline()
        check(line, (path, "Rust peer exited early"))
        return json.loads(line)

    def block(self, height, reuse):
        self.send({"block": height, "point": list(map(str, archive.PRESET)), "bytes": 65536 if reuse else 0})

    def finish(self, h):
        self.send({"finish": h})
        result = self.receive(h)
        check(result["finish"] == h, "wrong block cache")
        return result["stats"]

    def __enter__(self):
        try:
            check(select.select([self.child.stdout], [], [], 5)[0] and
                  self.receive("start") == {"peer": "perseverance/cairo-vm/live-window/v2"},
                  "expected the Perseverance live-window peer")
            return self
        except BaseException:
            self.child.kill()
            self.child.wait()
            raise

    def __exit__(self, kind, value, trace):
        if kind is not None:
            self.child.kill()
            self.child.wait()
            return
        self.child.stdin.close()
        extra = self.child.stdout.read(1)
        if extra:
            self.child.kill()
        check(self.child.wait() == 0 and not extra, "Rust peer error")


def benchmark(args):
    with ExitStack() as resources:
        peer = resources.enter_context(Peer(args.live))

        def create(peer=None):
            window = Window(args.fixtures, args.constants, not args.no_reuse, peer)
            return resources.enter_context(closing(window))

        left, right = create(), create(peer)
        if getattr(args, "native_clock", False):
            left.native_clock = NativeClock()
        auth = window_roots.Roots(args.oracle, args.fixtures, left) if args.oracle else None
        blocks, samples = [], []
        for sample in range(args.samples):
            times = [0, 0]
            # Alternate the whole-block order while each engine advances only its own overlay.
            order = (right, left) if sample % 2 else (left, right)
            for pair in zip(*(w.sweep() for w in order), strict=True):
                a, b = reversed(pair) if sample % 2 else pair
                h, steps, count, c_ns, logs, c_stats = a
                check(a[:3] == b[:3] and len(logs) == len(b[4]), (h, "coverage mismatch"))
                for i, (x, y) in enumerate(zip(logs, b[4])):
                    compare(x, y, (h, i))
                check(left.deltas == right.deltas, (h, "committed changes"))
                digest = sha256(archive.encode([logs, [window_roots.diff(**d) for d in left.deltas]]))
                record = dict(block=h, steps=steps, frames=count, transactions=len(logs),
                              journal_sha256=digest.hexdigest(), c_cache=c_stats, rust_cache=b[5])
                if not sample:
                    roots = auth.block(left.modern[f"{h}.json"], left.deltas,
                                       left.state[1, h-10]) if auth else None
                    blocks.append(dict(evidence=record, roots=roots, samples=[]))
                block = blocks[h-20061000]
                check(block["evidence"] == record, (h, "nondeterministic execution or cache"))
                block["samples"].append([c_ns, b[3]])
                times[0] += c_ns
                times[1] += b[3]
            check(len(blocks) == 100 and left.syscalls == right.syscalls, "window coverage")
            check(left.visible == right.visible == 3340, "visible call coverage")
            check(left.priced == right.priced and len(left.priced) == 374, "prepayment coverage")
            samples.append(times)
            print(f"sample {sample + 1}: C {times[0]/1e6:.3f} ms, "
                  f"Perseverance {times[1]/1e6:.3f} ms, {times[1]/times[0]:.3f}x", flush=True)
        report = dict(
            profile="live-window/v3", clock="CLOCK_THREAD_CPUTIME_ID", unit="ns",
            scope="native CPU, builtin deduction and hints between syscall callbacks",
            excluded="installation, host callbacks, final validation, receipts, trie and transport",
            gas="bounded Sierra and CairoSteps, pre-fee L1, BLOB and L2 derived live",
            visible_call_resources=left.visible,
            prepayment=dict(external=[], modes=left.modes, vectors=len(left.priced),
                            sha256=sha256(archive.encode(left.priced)).hexdigest(),
                            totals={key: sum(v[key] for v in left.priced) for key, _ in envelope.RESOURCES}),
            cache="off" if args.no_reuse else "512 pairs per block",
            cpu=args.cpu, c_flags=(ROOT / "build/.flags").read_text().splitlines(),
            meter_sha256=sha256((ROOT / "build/window-meter.so").read_bytes()).hexdigest(),
            c_sha256=sha256((ROOT / "build/libcvm.so").read_bytes()).hexdigest(),
            rust_sha256=sha256(args.live.read_bytes()).hexdigest(),
            archives=frames.HASH, constants=archive.CONSTANTS,
            openings=window_roots.OPENINGS if auth else None,
            totals=left.totals, syscalls=left.syscalls,
            columns=["c", "perseverance"], samples=samples, blocks=blocks,
            paired_median=statistics.median(r/c for c,r in samples),
            journal_sha256=sha256(archive.encode([b["evidence"]["journal_sha256"]
                                                  for b in blocks])).hexdigest())
        if getattr(args, "native_clock", False):
            left.native_clock.label(report)
        return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixtures", type=Path)
    parser.add_argument("--constants", type=Path, required=True)
    parser.add_argument("--live", type=Path, required=True, help="Perseverance build of live")
    parser.add_argument("--oracle", type=Path, help="trusted CVM-216 tools/oracle for Patricia checks")
    parser.add_argument("--cpu", type=int, help="pin both processes to this allowed Linux CPU")
    parser.add_argument("--samples", type=int, default=1)
    parser.add_argument("--native-clock", action="store_true",
                        help="diagnostic with both clocks inside the native runners")
    parser.add_argument("--no-reuse", action="store_true", help="disable both cross-call caches")
    parser.add_argument("--json", type=Path, help="new per-block evidence and clocks file")
    args = parser.parse_args()
    if args.cpu is not None:
        if args.cpu not in os.sched_getaffinity(0):
            parser.error("choose an allowed CPU")
        os.sched_setaffinity(0, {args.cpu})
    if not 1 <= args.samples <= 100:
        parser.error("expected 1 to 100 samples")
    if args.json and os.path.lexists(args.json):
        parser.error("choose a new JSON path")
    report = benchmark(args)
    if args.json:
        with args.json.open("x") as f:
            json.dump(report, f, indent=2)
            f.write("\n")
    print(json.dumps({k: v for k, v in report.items() if k != "blocks"}, sort_keys=True))
    print("100 block roots and 374 transaction boundaries recomputed" if args.oracle
          else "Patricia roots not checked (supply --oracle)")


if __name__ == "__main__":
    main()
