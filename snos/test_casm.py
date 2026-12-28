"""Cross-check V2 against the independent Python hashlib oracle."""
import gzip
import json
import os
from pathlib import Path
import subprocess
import sys

BF = Path(__file__).resolve().parents[1] / "blockifier"
sys.path.insert(0, str(BF / "oracle"))
from casm_hash import P, compiled_class


def example(code, **kwargs):
    return dict(bytecode=code, entry_points_by_type=dict(
        EXTERNAL=[], L1_HANDLER=[], CONSTRUCTOR=[]), **kwargs)


def entry(**kwargs):
    return dict(dict(selector=hex(P - 1), offset=0, builtins=["pedersen", "range_check"]),
                **kwargs)


def nested(depth):
    tree = 1
    for _ in range(depth):
        tree = [tree]
    return tree


def valid():
    yield example([])
    yield example([], bytecode_segment_lengths=0)
    yield example([], bytecode_segment_lengths=[0, [0]])
    # Exact blocks, partial blocks, long values crossing every word-pair
    # boundary, and the compact/long cutover in both leaf and parent digests.
    values = [0, 1, 2**32, 2**63 - 1, 2**63, 2**64 - 1, 2**64, 2**200, P - 1]
    for n in range(1, 34):
        code = [hex(values[i % len(values)]) for i in range(n)]
        yield example(["0x1"] * n)
        yield example(["0x1"] * (n - 1) + [hex(2**63)])
        for shape in (None, n, [n], [1] * n, [[0, n // 2], [n - n // 2]]):
            yield example(code, bytecode_segment_lengths=shape)
    yield example(["0x1"], bytecode_segment_lengths=nested(64))
    # Reverse JSON group order. The commitment follows the protocol order,
    # preserving the given order of rows and builtin names within a group.
    for offset in (0, 1, 8):
        casm = example(list(map(hex, values)))
        casm["entry_points_by_type"] = dict(
            CONSTRUCTOR=[entry(selector="0x0", builtins=[])],
            L1_HANDLER=[entry(selector="0x1", builtins=["a" * 31])],
            EXTERNAL=[entry(selector=hex(i), offset=i, builtins=["range_check"] * i)
                      for i in range(8)] + [entry(offset=offset)])
        yield casm
    for folder in ("fixtures", "signed"):
        for path in sorted((BF / folder).glob("*.casm.json.gz")):
            with gzip.open(path) as f:
                yield json.load(f)


def invalid():
    yield from (None, True, [], {}, {"bytecode": []}, example(None), example("0x0"))
    for word in (False, None, 1, "", "0x", "1", "0x-1", "0x1\x00", "0xg", hex(P),
                 "0x" + "0" * 65):
        yield example([word])
    for shape in (-1, 0, 2, True, 1.0, "1", [], {}, [None], [True], [1, -1],
                  [1, 1], [[0]], [[]], [2**64 - 1], nested(65)):
        yield example(["0x1"], bytecode_segment_lengths=shape)
    for group in (None, True, [], {}, {"EXTERNAL": [], "CONSTRUCTOR": []},
                  dict(EXTERNAL=[], L1_HANDLER=[], CONSTRUCTOR=[], EXTRA=[])):
        yield dict(example(["0x1"]), entry_points_by_type=group)
    for rows in (None, {}, [None], [[]], [{}], [entry(selector=hex(P))],
                 [entry(selector="0x1\x00")], [entry(selector=0)]):
        casm = example(["0x1"])
        casm["entry_points_by_type"]["CONSTRUCTOR"] = rows
        yield casm
    for key, invalid_values in (
        ("builtins", (None, {}, "", [None], [0], [""], ["\x00a"], ["é"], ["a" * 32])),
        ("offset", (None, False, -1, "0", 0.0, 1, 2**63, 2**64 - 1)),
    ):
        for value in invalid_values:
            casm = example(["0x1"])
            casm["entry_points_by_type"]["L1_HANDLER"] = [entry(**{key: value})]
            yield casm


def check(binary, cases, expect_valid):
    result = subprocess.run([binary], input=json.dumps(cases), text=True,
                            stdout=subprocess.PIPE, check=True)
    lines = result.stdout.splitlines()
    if len(lines) != len(cases):
        raise AssertionError("wrong number of CASM results")
    for i, (casm, got) in enumerate(zip(cases, lines)):
        expected = hex(compiled_class(casm)) if expect_valid else "invalid"
        if got != expected:
            raise AssertionError(f"CASM case {i}: got {got}, expected {expected}")


def main(binary):
    good, bad = list(valid()), list(invalid())
    check(binary, good, True)
    check(binary, bad, False)
    print(f"CASM V2 matched {len(good)} oracle hashes and rejected {len(bad)} invalid inputs")
    # Optional execution fixture. Feed one class at a time to bound the
    # extra serialization, test driver and Python oracle memory footprint.
    if path := os.getenv("SNOS_CASM_EXECUTION"):
        with gzip.open(path) as f:
            classes = json.load(f)["classes"]
        if not classes:
            raise AssertionError("execution fixture contains no classes")
        for row in classes.values():
            check(binary, [row["class"]], True)
        print(f"CASM V2 matched {len(classes)} execution fixture hashes")


if __name__ == "__main__":
    main(sys.argv[1])
