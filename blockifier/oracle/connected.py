"""Replay all 200 modern blocks from one pinned parent at 20,060,999."""
import argparse
from pathlib import Path

import continuation
import followup
import mixed


def requests():
    # Open all subsequent keys at the *original* parent. The standalone
    # proofs from 20,061,150 and 20,061,151 cannot initialize this run.
    for name, spec, first, last, classes in (
            ("proxy", mixed.keys(), mixed.HEIGHT, mixed.HEIGHT, list(mixed.LEGACY)),
            ("remaining", followup.keys(), followup.FIRST, followup.LAST, [])):
        for file, query in continuation.openings(spec, first, last, continuation.PARENT, classes):
            yield f"{name}-{file}", query


def extend(directories, tree, seed, modern):
    first, proxy, remaining, proofs = directories
    continuation.extend(first, tree, seed, modern)
    continuation.blocks(proxy, modern, mixed.HEIGHT, mixed.HEIGHT,
                        followup.HISTORY[str(mixed.HEIGHT)])
    continuation.blocks(remaining, modern, followup.FIRST, followup.LAST, followup.FINAL)
    block = modern[f"{mixed.HEIGHT}.json"]["block"]
    mixed.trace_check(proxy, block, mixed.keys())
    if (modern[f"{continuation.LAST}.json"]["block"]["new_root"] != mixed.ROOT or
            block["new_root"] != followup.ROOT or
            modern[f"{mixed.HEIGHT - 10}.json"]["block"]["block_hash"] != mixed.DELAYED):
        raise ValueError("mixed block anchors")

    for file, query in requests():
        seed["reads"].extend(continuation.include(tree, seed["parent"], query,
                                                  continuation.load(proofs / file)))
    # The proxy and its implementation are already present in the initial
    # state. A zero class leaf alone would not establish their identities.
    sender = block["transactions"][1]["transaction"]["sender_address"]
    tree.check_reads([["H", sender, "0x0", mixed.PROXY],
                      ["S", sender, mixed.SLOT, mixed.IMPLEMENTATION]])
    if set(mixed.LEGACY) & seed["classes"].keys():
        raise ValueError("conflicting class formats")
    return [mixed.legacy_image(proxy, h, tree) for h in mixed.LEGACY]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    directory = parser.parse_args().directory
    directory.mkdir(parents=True, exist_ok=True)
    continuation.capture_proofs(directory, requests())
