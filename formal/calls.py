"""Compile Quint ITF actions into tiny nested CASM calls. Compare public effects."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def decode(x):
    for key, ctor in (("#bigint", int), ("#map", dict), ("#tup", tuple), ("#set", set)):
        if key in x:
            return ctor(x[key])
    return x


def felt(name):
    return int.from_bytes(name.encode(), "big")


def scripts(history):
    # Each dynamic call is a separate selector. Compile its own instructions
    # even when it re-enters a contract whose frame is still live.
    entries = [[]]
    active = [0]
    for op in history:
        kind = op["kind"]
        entries[active[-1]].append(op)
        if kind == "call":
            op["selector"] = len(entries)
            active.append(len(entries))
            entries.append([])
        elif kind in ("return", "fail"):
            active.pop()
    if active:
        raise ValueError("unclosed script")
    return entries


def closing(history):
    """Each called entry with the index of the operation that ends it."""
    active = []
    for i, op in enumerate(history):
        if op["kind"] == "call":
            active.append(op)
        elif op["kind"] in ("return", "fail") and active:
            yield i, active.pop()


def assemble(entries, fault):
    image, hints, pcs = [], [], []
    emit = image.append

    def push(x):
        emit(0x480680017fff8000)  # [ap++] = immediate
        emit(x)

    def put(i):
        emit(0x400280007ffb7fff + (i << 32))  # system[i] = [ap-1]

    def expect(i, x):
        push(x)
        put(i)  # write-once memory checks the response

    def span(start, end):
        for index in (start, end):
            emit(0x482680017ffc8000)  # [fp-4] + index, in calldata
            emit(index)
            put(cursor[0])
            cursor[0] += 1

    def counter():
        nonlocal pending
        if left is None:
            emit(0x480a7ffa7fff8000)  # raw entry gas
        else:
            emit(0x480280007ffb8000 + (left << 32))

        if pending:
            emit(0x482480017fff8000)
            emit(2**251 + 17*2**192 + 1 - pending)
            pending = 0

    names = {"lowWrite": "StorageWrite", "write": "StorageWrite", "emit": "EmitEvent", "send": "SendMessageToL1",
             "lowSend": "SendMessageToL1", "call": "CallContract",
             "pre": "CallContract", "lowCall": "CallContract"}
    for index, ops in enumerate(entries):
        pcs.append(len(image))
        left, system, pending = None, 0, 0
        for op in ops:
            kind, value = op["kind"], op["value"]
            if kind == "tick":
                pending += value
                continue
            if kind == "lowTick":
                continue
            if kind in ("return", "fail"):
                if fault == "assert" and index == 2:
                    push(1)
                    emit(0x400680017fff7fff)  # assert [ap-1] = 2
                    emit(2)
                counter()
                if value:
                    emit(0x482480017fff8000)
                    emit(10001 if fault == "refund" and index == 1 else value)
                emit(0x482680017ffb8000)  # outgoing system pointer
                emit(system)
                push(int(kind == "fail"))
                if index and kind == "fail":
                    # One panic word, preserved *before* the failure marker.
                    image.extend([0x482680017ffc8000, 7, 0x482680017ffc8000, 8])
                else:
                    image.extend([0x480a7ffc7fff8000]*2)  # empty calldata prefix
                emit(0x208b7fff7fff7ffe)
                continue
            expect(system, felt(names[kind]))
            counter()
            put(system+1)
            cursor = [system+2]
            failed = kind in ("lowSend", "lowCall", "lowWrite", "pre")
            data = []
            if kind in ("write", "lowWrite"):
                for i, x in enumerate((0, op["at"][1], value)):
                    expect(system+2+i, x)
                cursor[0] += 3
            elif kind == "emit":
                span(value, value+1)
                span(0, 0)
            elif kind in ("send", "lowSend"):
                expect(system+2, 2**160 if fault == "address" else 99)
                cursor[0] += 1
                span(value, value+1)
            else:
                sel = op.get("selector", 0)
                if kind == "call":
                    failed = entries[sel][-1]["kind"] == "fail"
                expect(system+2, value)
                expect(system+3, sel+1)
                cursor[0] += 2
                span(0, 16)
            hints.append((len(image), system))
            left = cursor[0]
            expect(left+1, int(failed))
            if kind in ("lowSend", "lowCall", "lowWrite", "pre"):
                data.append("Out of gas")
            if kind == "call" and failed:
                data.append(7)
            if kind == "pre" or (kind == "call" and failed):
                data.append("ENTRYPOINT_FAILED")
            if data:
                for i, word in enumerate(data):
                    emit(0x480280007ffb8000 + ((left+2) << 32))  # span start
                    emit(0x480080007fff8000 + (i << 32))  # read span[i]
                    emit(0x400680017fff7fff)
                    emit(felt(word) if isinstance(word, str) else word)
                emit(0x480280007ffb8000 + ((left+2) << 32))
                emit(0x482480017fff8000)
                emit(len(data))
                put(left+3)  # exact end of failure data
            system = left + (4 if failed or kind == "call" else 2)
    return image, hints, pcs


def run(binary, state, fault=None):
    history = state["history"]
    entries = scripts(history)
    image, hints, pcs = assemble(entries, fault)
    cap = 1 if fault == "capacity" else 32
    data = [len(image), len(hints), len(pcs), 990000, cap,
            *map(hex, image), *(v for pair in hints for v in pair), *pcs]
    got = subprocess.check_output([binary], input=" ".join(map(str, data)), text=True)
    failed = state["failed"]
    panic = int(0 in failed)
    results = sum(o["kind"] == "return" and not (failed & o["inside"]) for o in history)
    status, reason = "panicked" if panic else "returned", 0
    gas = state["gas"]
    slots = state["storage"]
    # A call that cannot pay its entry (pre) has a record too.
    calls = 1+sum(o["kind"] in ("call", "pre") for o in history)
    syscalls = sum(o["kind"] not in ("tick", "lowTick", "return", "fail") for o in history)
    if fault:
        # CvmReason: a malformed argument, a full list of messages, a program
        # that gives back more than its entry charge, a failed assertion.
        status, reason = {"address": ("ended", 4), "capacity": ("unsupported", 11),
                          "refund": ("unsupported", 17), "assert": ("ended", 1)}[fault]
        # What the history did until then. The syscall that stops everything is
        # counted, and so is an open call.
        sends = [i for i, o in enumerate(history) if o["kind"] == "send"]
        ends = {o["selector"]: i for i, o in closing(history)}
        last = {"address": lambda: sends[0]+1, "capacity": lambda: sends[1]+1,
                "refund": lambda: ends[1], "assert": lambda: ends[2]}[fault]()
        done = [o["kind"] for o in history[:last]]
        calls = 1+done.count("call")+done.count("pre")
        syscalls = sum(k not in ("tick", "lowTick", "return", "fail") for k in done)
        results = gas = 0
        slots = {(a,k): 5 if (a,k)==(1,0) else 0 for a in (1,2) for k in (0,1)}
    rows = [f"{status} {reason} {gas} {calls} {results} {syscalls}"]
    rows.extend(f"slot {a} {k} {v}" for (a,k),v in sorted(slots.items()))
    if not fault:
        for o in history:
            if o["kind"] == "write" and not (failed & o["inside"]):
                a,k = o["at"]
                rows.append(f"write {a} {k} {o['value']}")
        rows.extend(f"emit {a} {v}" for a,v in state["events"])
        rows.extend(f"send {a} 99 {v}" for a,v in state["messages"])
    if got.splitlines() != rows*2:
        raise ValueError((fault, "expected each pass", rows, "actual", got))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("driver", type=Path)
    p.add_argument("--quint", default=os.environ.get("QUINT", "quint"))
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([args.quint, "test", str(Path(__file__).with_name("Calls.qnt")),
                        "--backend=typescript", "--out-itf", tmp+"/{test}.json"], check=True)
        paths = sorted(Path(tmp).glob("*.json"))
        required = {"caughtTest", "propagateTest", "afterSuccessTest", "successTest", "siblingTest"}
        required.update(prefix + op + "Test" for prefix in ("low", "exact")
                        for op in ("Send", "Call", "Entry", "Write"))
        if not required <= {path.stem for path in paths}:
            raise ValueError("missing Quint traces")
        for path in paths:
            result = json.loads(path.read_text(), object_hook=decode)["states"][-1]
            run(args.driver.resolve(), result)
            if path.stem == "caughtTest":
                for fault in ("address", "capacity", "assert"):
                    run(args.driver.resolve(), result, fault)
            if path.stem == "exactEntryTest":
                run(args.driver.resolve(), result, "refund")
        subprocess.run([args.quint, "run", str(Path(__file__).with_name("Calls.qnt")),
                        "--backend=typescript", "--seed=0x884", "--invariant=inv", "--verbosity=1",
                        "--max-samples=64", "--n-traces=64", "--max-steps=22",
                        "--out-itf", tmp+"/run_{seq}.json"], check=True)
        closed = 0
        for path in Path(tmp).glob("run_*.json"):
            result = json.loads(path.read_text(), object_hook=decode)["states"][-1]
            if not result["frames"]:
                run(args.driver.resolve(), result)
                closed += 1
        if closed < 32:
            raise ValueError("too few complete random scripts")
    print(f"Nested CASM: {len(paths)} directed, {closed} completed random ITF traces, four controls, each twice")


if __name__ == "__main__":
    main()
