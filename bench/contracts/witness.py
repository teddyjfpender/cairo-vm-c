"""Capture signed or swap frames and compare them to traced CASM and assigned replay."""
import argparse
import ctypes as c
from hashlib import file_digest, sha256
import json
import os
from pathlib import Path
import sys

if __name__ == "__main__":
    os.environ["CVM_ROUTE_BUILD"] = "capture"

from frames import ROOT, check, checked, hexes, vm
from routes import Chain
import blockwork
import trades

sys.path.insert(0, str(ROOT/"tools"))
import assigned

Observer = c.CFUNCTYPE(c.c_int, vm.Ptr, c.POINTER(trades.Contract), c.POINTER(trades.Entry),
                       vm.Word, vm.Word)


def line(obj):
    return (json.dumps(obj, separators=(",", ":")) + "\n").encode()


def snapshot(v, length, segments):
    def raw(x):
        if x.kind == 1:
            return int(x.v.f)
        if x.kind == 2:
            return [x.v.p.seg, x.v.p.off]
        check(x.kind == 0, "invalid cell tag")
        return None
    return [[raw(vm.read(v, vm.Addr(s, i))) for i in range(length-1 if s == 0 else 0,
                                                          vm.size(v, s))]
            for s in range(segments)]


class Capture:
    def __init__(self, requests, answers):
        self.requests, self.answers = requests, answers
        self.images = {}
        self.expected = []
        self.cursor = self.frames = self.steps = 0
        self.error = None
        self.signed_hash = None
        self.callback = Observer(self.observe)

    def image(self, image):
        if image.program not in self.images:
            words = hexes(image.casm["bytecode"])
            # Synthetic class IDs bind the code in this experiment only.
            digest = sha256(b"".join(w.to_bytes(32, "little") for w in words)).hexdigest()
            ref = dict(image=len(self.images), class_hash="sha256:" + digest)
            data = line(dict(profile=assigned.PROFILE, **ref, words=words))
            self.requests.write(data)
            self.images[image.program] = dict(**ref, image_sha256=sha256(data).hexdigest())
        return self.images[image.program]

    def traced(self, frame):
        """The separate Python syscall host runs the traced C engine."""
        steps = frame.chain.results[-1][4]
        rows = [frame.trace[i].row() for i in range(steps)] + [vm.regs(frame.v).row()]
        data = snapshot(frame.v, frame.image.length, frame.host.next_segment)
        check(data[0][0] == 0x208B7FFF7FFF7FFE, "missing return trailer")
        expected = (frame.image.program, frame.addr, int(frame.call["entry_point_selector"], 16),
                    frame.pc, steps, data, rows[-1])
        self.expected.append(expected)
        identity = dict(block=0, transaction=self.index, transaction_hash=f"synthetic-{self.index}",
                        path=f"trade[{self.index}].return[{len(self.expected)-1}]")
        if self.signed_hash:
            identity.update(block=20061000, transaction_hash=self.signed_hash,
                            path=f"invoke[0].return[{len(self.expected)-1}]")
        request = dict(identity, profile=assigned.PROFILE, **self.image(frame.image),
                       initial=rows[0], stop_pc=list(frame.stop), segments=data)
        raw = line(request)
        self.requests.write(raw)
        response = {key: request[key] for key in
                    ("block", "transaction", "transaction_hash", "class_hash", "path")}
        response.update(request_sha256=sha256(raw).hexdigest(), registers=rows)
        self.answers.write(line(response))
        self.steps += steps
        self.frames += 1

    def observe(self, v, contract, entry, steps, segments):
        """The native host still runs untraced, including fast hint paths."""
        try:
            image, point = contract.contents, entry.contents
            actual = (image.code, int(image.address), int(point.selector), point.pc, steps,
                      snapshot(v, image.length, segments), vm.regs(v).row())
            expected = self.expected[self.cursor]
            fields = ("code", "address", "selector", "entry", "steps", "memory", "end")
            for name, a, e in zip(fields, actual, expected, strict=True):
                check(a == e, ("native call mismatch", self.index, self.cursor, name))
            self.cursor += 1
            return 1
        except BaseException as exc:
            self.error = exc
            return 0

    def attach(self, chain, hosts):
        observe = trades.bind("observe", None, vm.Ptr, Observer)
        chain.trace = True
        chain.observe = self.traced
        for host in hosts:
            observe(host.r, self.callback)

    def signed(self, chain, hosts, live):
        self.attach(chain, hosts)
        self.signed_hash = hex(chain.context.tx_hash)
        self.index = 0

        def record(frame):
            self.traced(frame)
            chain.record(frame)

        chain.observe = record
        try:
            chain.run(hosts[0])
            check(len(self.expected) == self.cursor == 5, "expected five signed frames")
            self.cursor = 0
            hosts[1].set_context(chain.context, chain.witnesses)
            for call, receipt in zip(chain.calls_in, chain.receipts, strict=True):
                hosts[1].verify([call], receipt)
            check(self.cursor == 5, "missing cached frames")
        finally:
            if self.error is not None:
                raise self.error
        if live:
            chain.compare(live, 0)
        self.summary(hosts)

    def compare(self, chain, hosts, trades_count, paths, kind=None):
        self.attach(chain, hosts)
        transactions = (blockwork.block(chain, kind, trades_count)[0] if kind else
                        [chain.transaction(i, paths) for i in range(trades_count)])
        receipts = []
        for i, calls in enumerate(transactions):
            self.index = i
            self.expected.clear()
            receipt = blockwork.execute(chain, calls) if kind else chain.execute(calls)
            receipts.append(receipt)
            check(len(self.expected) == receipt["calls"] > 0, "missing traced calls")
            for host in hosts:
                self.cursor = 0
                if chain.context:
                    host.set_context(chain.context, chain.witnesses)
                try:
                    host.verify(chain.envelope(calls), receipt)
                finally:
                    if self.error is not None:
                        raise self.error
                check(self.cursor == len(self.expected), "missing native calls")
        if kind:
            print("receipts_sha256", blockwork.digest(receipts))
        self.summary(hosts)

    def summary(self, hosts):
        print(f"matched {self.frames} native frames, {self.steps} steps, "
              f"{len(self.images)} images, pair cache {hosts[-1].stats()}, "
              f"component hits {hosts[-1].components()}", flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artifacts", type=Path, nargs="?")
    p.add_argument("openzeppelin", type=Path, nargs="?")
    p.add_argument("--signed", type=Path, help="use the archived Argent transaction instead")
    p.add_argument("--live", type=Path, help="also check the signed frames with Rust")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--routes", type=int, choices=(1, 8), default=8)
    p.add_argument("--traders", type=int, choices=range(1, 129), default=32, metavar="N")
    p.add_argument("--account", type=Path)
    p.add_argument("--kind", choices=blockwork.KINDS, help="same workload as blocks.py")
    p.add_argument("--seed", type=int, default=218)
    args = p.parse_args()
    if args.kind and (args.signed or not args.account or args.routes != 8):
        p.error("--kind requires the account artifact, default routes and synthetic inputs")
    if args.signed:
        if args.artifacts or args.openzeppelin or args.account or args.traders != 32 or args.routes != 8:
            p.error("use --signed without swap options")
        from captured import Capture as Signed
    elif not (args.artifacts and args.openzeppelin) or args.live:
        p.error("supply both artifact paths or use --signed [with --live]")
    directory = args.output
    directory.mkdir(parents=True, exist_ok=False)
    if args.kind:
        chain = blockwork.prepare(args)
    else:
        chain = Signed(args.signed) if args.signed else Chain(args)
    hosts = []
    source, target = directory/"requests.jsonl", directory/"traced.jsonl"
    try:
        if not args.signed and not args.kind:
            chain.setup()
        hosts.append(trades.Native(chain))
        hosts.append(trades.Native(chain, True))
        checked(trades.cache_components(hosts[-1].cache, 512))
        with source.open("xb") as src, target.open("xb") as dst:
            capture = Capture(src, dst)
            if args.signed:
                capture.signed(chain, hosts, args.live)
            else:
                capture.compare(chain, hosts, args.traders, args.routes, args.kind)
    finally:
        for host in hosts:
            host.close()
        chain.close()
    with source.open("rb") as src, target.open("rb") as dst:
        for answer, expected in zip(assigned.answer(src), dst, strict=True):
            check(line(answer) == expected, "traced and assigned registers differ")
    for path in (source, target):
        with path.open("rb") as stream:
            print(path.name, file_digest(stream, "sha256").hexdigest())


if __name__ == "__main__":
    main()
