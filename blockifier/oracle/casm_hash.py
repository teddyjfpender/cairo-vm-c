#!/usr/bin/env python3
"""Offline alternative to 'fees --class-hash' for the V2 window fixture.

Input comes from the pinned CASM archive, one JSON object per line. The
caller independently binds every result to the parent Patricia opening.
This only computes hashes. It does not validate or execute a class.
"""
import hashlib
import json
import struct
import sys


P = 2**251 + 17 * 2**192 + 1


def digest(values):
    # starknet_api V2 uses big-endian word order and little-endian bytes
    # within each 32-bit word. Bit 255 tags the long encoding.
    data = bytearray()
    for number in values:
        if not 0 <= number < P:
            raise ValueError("noncanonical field element")
        if number < 2**63:
            data.extend(struct.pack("<II", number >> 32, number & 0xffffffff))
        else:
            words = struct.unpack(">8I", (number + 2**255).to_bytes(32, "big"))
            data.extend(struct.pack("<8I", *words))
    return int.from_bytes(hashlib.blake2s(data).digest(), "little") % P


def short_string(s):
    return int.from_bytes(s.encode("ascii"), "big")


def entries(rows):
    return digest(x for row in rows for x in (
        int(row["selector"], 16), int(row["offset"]),
        digest(map(short_string, row["builtins"]))))


def compiled_class(casm):
    code = casm["bytecode"]
    offset = 0

    def segment(lengths):
        nonlocal offset
        if type(lengths) is int:
            start = offset
            if lengths < 0 or lengths > len(code) - start:
                raise ValueError("invalid bytecode length")
            offset += lengths
            return lengths, digest(int(code[i], 16) for i in range(start, offset))
        if not isinstance(lengths, list) or not lengths:
            raise ValueError("invalid segment tree")
        children = [segment(child) for child in lengths]
        size = sum(length for length, _ in children)
        return size, (digest(n for pair in children for n in pair) + 1) % P

    lengths = casm.get("bytecode_segment_lengths")
    size, code_hash = segment(len(code) if lengths is None else lengths)
    if size != len(code):
        raise ValueError("incomplete bytecode")
    table = casm["entry_points_by_type"]
    hashes = [entries(table[k]) for k in ("EXTERNAL", "L1_HANDLER", "CONSTRUCTOR")]
    return digest([short_string("COMPILED_CLASS_V1"), *hashes, code_hash])


if __name__ == "__main__":
    if sys.argv[1:] != ["--class-hash"]:
        raise SystemExit("expected --class-hash")
    for line in sys.stdin:
        print(hex(compiled_class(json.loads(line))))
