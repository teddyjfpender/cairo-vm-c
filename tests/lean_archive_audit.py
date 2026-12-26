"""Check newly assigned CPU streams with the pinned external Python frame adapter.

Use a separate checkout of 804f25e7be81934143bfda3439a732cf109b9023.
This rebuilds the input digest and call tree from the archive and checks the ABI,
syscall packets, parent-step boundaries and transaction history. It neither
supplies an independent register trace nor authenticates the state root.
"""

import argparse
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import sys
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--source", type=Path, required=True)
p.add_argument("--requests", type=Path, required=True)
p.add_argument("--answers", type=Path, required=True)
p.add_argument("--discarded", action="store_true")
p.add_argument("--block", type=int)
p.add_argument("--transaction", type=int)
args = p.parse_args()
if args.transaction is not None and args.block is None:
    p.error("--transaction requires --block")
if args.block is not None and not 20061000 <= args.block <= 20061099:
    p.error("block outside mainnet capture")
# Load the original checker in this separate process, so it imports its own
# frames.py rather than the C host module of the same name.
sys.path.insert(0, str((args.source / "scripts").resolve()))
from check_perseverance_frames import Comparison, inputs, parse, encode, require, same
import archive, frames, invoke, services, replay
from observations import canonical_blocks


class Audit:
    def __init__(self, raw, replies, classes, history):
        self.raw, self.replies, self.classes, self.history = raw, replies, classes, history
        self.digest = sha256()
        self.comparison = Comparison(None, None, None, None)
        self.decoder = inputs.Source(None, classes, history, self.comparison)
        self.words = {}

    def take(self, path, phase):
        # The external adapter issues its own image declarations from the pinned
        # classes. The final digest comparison covers these exact lines as well.
        while True:
            line = self.raw.readline()
            self.digest.update(line)
            row = parse(line)
            if "words" not in row:
                break
        answer = parse(self.replies.readline())
        for field in ("block", "transaction", "transaction_hash", "class_hash", "path"):
            same(row[field], answer[field], path + "." + field)
        same(sha256(line).hexdigest(), answer["request_sha256"], path + ".request_sha256")
        same(path, row["path"], path + ".path")
        memory = [[hex(x) if type(x) is int else x for x in s] for s in row["segments"]]
        gas = memory[1][len(row["builtins"])]
        trace = dict(
            phase=phase,
            class_hash=row["class_hash"],
            selector=row["selector"],
            initial_gas=int(gas, 16),
            syscall=row["stop_pc"][0] - 2,
            registers=answer["registers"],
            segments=memory,
            children=[],
        )
        return row, trace

    def visible(self, call, path, phase):
        req, t = self.take(path, phase)
        key = call["class_hash"]
        same(key, req["class_hash"], path + ".image")
        row = frames.normalize(
            t, call, path, self.classes[key]["class"], req["image"], self.history.sites[key]
        )
        inputs.abi(row, False)
        if key not in self.words:
            self.words[key] = [int(x, 16) for x in self.classes[key]["class"]["bytecode"]]
        self.comparison(call, row, self.words[key])
        t["children"] = [
            self.visible(child, f"{path}.children[{i}]", phase)
            for i, child in enumerate(call["calls"])
        ]
        return t

    def attempted(self, path, caller):
        req, t = self.take(path, "revert")
        s = t["syscall"]
        stack = t["segments"][1]
        call = dict(
            contract_address=req["owner"],
            class_hash=req["class_hash"],
            caller_address=caller,
            entry_point_type=req["entry_point_type"],
            entry_point_selector=req["selector"],
            call_type="CALL",
            calldata=t["segments"][s + 1],
            is_reverted=stack[-3] == "0x1",
            result=services.span(t, *stack[-2:]),
            calls=[],
        )
        for v in services.visits(t, self.history.sites[req["class_hash"]], path):
            if v.name == "CallContract":
                at = f'{path}.children[{len(t["children"])}]'
                c, r = self.attempted(at, call["contract_address"])
                call["calls"].append(c)
                t["children"].append(dict(r, parent_step=v.step))
        return call, t

    def check(self, blocks):
        for block in canonical_blocks(blocks):
            h = block["block_number"]
            self.history.begin(h)
            for i, tx in enumerate(block["transactions"]):
                skip = args.discarded and tx["revert_reason"] is None
                if args.block is not None and h != args.block:
                    skip = True
                if args.transaction is not None and i != args.transaction:
                    skip = True
                if not skip:
                    self.comparison.start(
                        dict(block=h, transaction=i, transaction_hash=tx["transaction_hash"])
                    )
                    path = f"block[{h}].transactions[{i}]"
                    if args.discarded:
                        # The public trace has no execution body. Pass the reconstructed
                        # call tree to the original private journal and ABI checker.
                        call, t = self.attempted(path + ".discarded", "0x0")
                        self.decoder.stream = BytesIO(
                            encode(dict(block=h, index=i, call=call, trace=t))
                        )
                        self.decoder.discarded(h, i, tx, path + ".discarded", True)
                    else:
                        traces = [
                            self.visible(c, path + "." + p, p)
                            for p, c in zip(frames.PHASES, tx["calls"], strict=True)
                            if "revert_reason" not in c
                        ]
                        self.history.transaction(dict(block=h, transaction=i, traces=traces), tx)
                        self.history.actions.clear()
                self.history.commit(tx["state_diff"])
        require(
            self.comparison.frames > 0 and not self.raw.read(1) and not self.replies.read(1),
            "empty selection or trailing rows",
        )
        same(self.comparison.inputs.hexdigest(), self.digest.hexdigest(), "rebound inputs")
        print(
            "Rebuilt inputs",
            self.digest.hexdigest(),
            "frames",
            self.comparison.frames,
            "steps",
            self.comparison.steps,
            flush=True,
        )


with tempfile.TemporaryDirectory() as tmp, args.requests.open("rb") as data, args.answers.open(
    "rb"
) as responses:
    d = Path(tmp)
    archive.restore("modern", d)
    count = 100 if args.block is None else args.block - 20061000 + 1
    _, blocks = replay.prepare(d, 20061000, count)
    anchor = invoke.restore()
    blocks_in, reads = invoke.prepare(d, count, anchor)
    history = services.History(anchor["classes"], blocks_in, reads)
    Audit(data, responses, anchor["classes"], history).check(blocks)
