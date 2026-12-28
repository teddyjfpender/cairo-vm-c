"""Lower authenticated mainnet input to words. Never interpret hint source."""
import argparse
import gzip
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "blockifier/legacy"))
from compile import lower, number
from replay import GENESIS_CLASS, SHA256, same, unique

HINTS = ("ALLOC", "SYSCALL", "NOT_ZERO", "NN", "SPLIT", "IS_SMALL", "IS_250",
         "MEMCPY", "CONTINUE", "EXIT")


def load(path):
    data = path.read_bytes()
    same(hashlib.sha256(data).hexdigest(), SHA256, "archive digest")
    return json.loads(gzip.decompress(data), object_pairs_hook=unique)


def image(archive):
    words, builtins, entries, hints = lower(archive["class.json"])
    same(builtins, [5, 2, 4], "builtin order")
    yield from [0x434149524f30, number(GENESIS_CLASS), len(words), *words, len(hints)]
    for pc, kind, refs in hints:
        yield from [pc, HINTS.index(kind)]
        for mode, fp, offset, extra in refs:
            if mode != 1 and kind != "SPLIT":
                raise ValueError("unsupported indirect reference")
            yield from [offset + 32768 + fp * 65536 + (mode - 1) * 131072, extra]
    yield len(entries)
    for category, pc, name in entries:
        yield from [category, name, pc]
    yield 100
    for i in range(100):
        record = archive[f"{i:04}.json"]
        block = record["block"]
        same(block["block_number"], i, "height")
        same(block["sequencer_address"], "0x0", "sequencer")
        yield from [i, len(block["transactions"])]
        for row in block["transactions"]:
            tx = row["transaction"]
            same(tx["version"], "0x0", "version")
            same(tx.get("signature", []), [], "signature")
            if tx["type"] == "DEPLOY":
                args = tx["constructor_calldata"]
                yield from [1, number(tx["contract_address_salt"]), number(tx["class_hash"])]
            else:
                same((tx["type"], tx["max_fee"]), ("INVOKE", "0x0"), "envelope")
                args = tx["calldata"]
                yield from [0, number(tx["contract_address"]), number(tx["entry_point_selector"])]
            yield len(args)
            yield from map(number, args)


def write(archive, path):
    path.write_text("".join(f"{word:#x}\n" for word in image(archive)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    write(load(options.archive), options.output)
