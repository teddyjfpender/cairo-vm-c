#!/usr/bin/env python3
"""Serve the assigned-cpu/v1 JSONL protocol from CVM-216.

Only the CPU consumes the assigned cells. The C VM cannot supply missing
witness cells or consult an expected register row. Image identity uses the
exact input line including its terminator.
"""
from hashlib import sha256
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import vm

PROFILE = "cairo-vm-lean/assigned-cpu/v1"
LIMIT = (1 << 47) - 1
STEPS = 100000


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def unique(items):
    obj = dict(items)
    require(len(obj) == len(items), "duplicate key")
    return obj


def number(n):
    vm.natural(n, vm.P - 1)
    return vm.Felt((vm.Word * 4)(*(n >> (64*i) for i in range(4))))


def address(pair, n):
    require(type(pair) is list and len(pair) == 2, "bad address")
    return vm.Addr(vm.natural(pair[0], n-1), vm.natural(pair[1], LIMIT))


def frame(row, saved, fast, observer=None):
    identity, digest, p, size = saved
    require(row["image_sha256"] == digest and row["class_hash"] == identity,
            "image binding mismatch")
    segments = row["segments"]
    n = len(segments)
    require(type(segments) is list and 2 <= n <= 1024
            and all(type(s) is list for s in segments)
            and len(segments[0]) == 2 and sum(map(len, segments)) <= 131072,
            "invalid memory shape")
    pcseg, pc, ap, fp = row["initial"]
    entry = address([pcseg, pc], n)
    stop = address(row["stop_pc"], n)
    require(entry.seg == 0 and entry.off < size and stop.seg >= 2 and stop.off == 0,
            "bad entry or stop")
    r = vm.Regs(entry, vm.natural(ap, LIMIT), vm.natural(fp, LIMIT))
    caps = (vm.Word * n)(*(len(s) for s in segments))
    caps[0] += size
    v = vm.new(p, caps, n, 0)
    if not v:
        raise MemoryError("frame allocation failed")
    try:
        for seg, cells in enumerate(segments):
            for off, x in enumerate(cells, size if seg == 0 else 0):
                if x is None:
                    continue
                if type(x) is int:
                    val = vm.Value(1, vm.Payload(f=number(x)))
                else:
                    val = vm.Value(2, vm.Payload(p=address(x, n)))
                rc = vm.write(v, vm.Addr(seg, off), val)
                require(not rc, vm.error(rc).decode())
        vm.start(v, r)
        vm.assigned_only(v, 1)
        vm.require_v4(v, 1)
        done = vm.Word()
        trace = (vm.Regs * STEPS)()
        rc = vm.execute(v, STEPS, vm.c.byref(stop), trace, vm.c.byref(done), fast)
        end = vm.regs(v)
        require(not rc, f"step {done.value} pc={end.row()[:2]}: {vm.error(rc).decode()}")
        require(end.row()[:2] == row["stop_pc"], "budget expired")
        registers = [trace[i].row() for i in range(done.value)] + [end.row()]
        require(all(x[0] < n and min(x) >= 0 and max(x) <= LIMIT for x in registers),
                "outside assigned CPU bounds")
        if observer is not None:
            observer.frame(row, v, r, stop, end, trace, registers)
        return registers
    finally:
        vm.free(v)


def answer(stream, fast=True, observer=None):
    """An optional local benchmark can inspect the live images and checked traces."""
    images = []
    try:
        while raw := stream.readline(16 << 20):
            require(raw.endswith(b"\n"), "missing newline or oversized record")
            row = json.loads(raw, object_pairs_hook=unique)
            require(row["profile"] == PROFILE, "unknown profile")
            index = vm.natural(row["image"], 127)
            digest = sha256(raw).hexdigest()
            if "words" in row:
                words = row["words"]
                require(index == len(images) and type(words) is list and
                        0 < len(words) <= 131072, "invalid image")
                image = (vm.Felt * len(words))(*(number(x) for x in words))
                identity = row["class_hash"]
                p = vm.program(image, len(words))
                if not p:
                    raise MemoryError("invalid program")
                images.append((identity, digest, p, len(words)))
                if observer is not None:
                    observer.image(row)
                continue
            require(index < len(images), "missing image")
            result = {k: row[k] for k in ("block", "transaction", "transaction_hash",
                                          "class_hash", "path")}
            result.update(request_sha256=digest, registers=frame(row, images[index], fast, observer))
            yield result
    finally:
        for _, _, p, _ in images:
            vm.release(p)


if __name__ == "__main__":
    try:
        for response in answer(sys.stdin.buffer, "--ref" not in sys.argv):
            print(json.dumps(response, separators=(",", ":")))
    except (ValueError, KeyError, TypeError, MemoryError) as e:
        sys.exit(f"assigned CPU: {e}")
