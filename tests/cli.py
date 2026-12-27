"""Check the all-C command against both library paths and the export fixtures."""
import json
from pathlib import Path
import subprocess
import sys

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE / "tools"))
from run import run

COMMAND = Path(sys.argv[1]) if len(sys.argv) > 1 else BASE / "build/cairo-vm-c"


def invoke(raw, *args, failure=False):
    p = subprocess.run([COMMAND, *args], input=raw, capture_output=True)
    if failure:
        if p.returncode not in (1, 2) or p.stdout or not p.stderr:
            raise AssertionError((args, p.returncode, p.stderr[:300]))
    elif p.returncode or p.stderr:
        raise AssertionError((args, p.returncode, p.stderr[:300]))
    return p.stdout


def invalid(doc):
    def change(**changes):
        return json.dumps({**doc, **changes}).encode()

    raw = change()
    yield b""
    yield raw[:-1]
    yield raw + b"x"
    yield raw + b"\x00"
    yield raw[:-1] + b', "hints": {}}'
    yield raw[:-1] + b', "h\\u0069nts": {}}'
    yield raw[:-1] + b', "metadata": 1.0e+}'
    yield raw[:-1] + b', "metadata": [1,]}'
    yield raw[:-1] + b', "metadata": "' + b'\\'
    yield raw[:-1] + b', "metadata": ' + 66*b'[' + b'0' + 66*b']' + b'}'
    yield change(prime="0x7")
    yield change(hints={"0": []})
    yield change(data=[doc["prime"]])
    yield change(data=["0x1" + 66*"0"])
    yield change(data=["0x"])
    yield change(data=["10"])
    yield change(data=[])
    yield change(builtins=["unknown"])
    yield change(builtins=["output", "output"])
    yield change(identifiers={})
    for pc in (-1, 1.5, True, 10**64, len(doc["data"])):
        yield change(identifiers={"__main__.main": {"pc": pc}})
    yield change(identifiers={}).replace(b'"identifiers": {}',
                                         b'"identifiers": {"__main__.main": {"pc":0,"pc":1}}')


def lost_pointer():
    """A run that succeeds, with a pointer in its output that has no final address.

    The words after the program fill more than one buffer of the encoder.
    """
    doc = json.loads((BASE / "bench/proof_output.json").read_bytes())
    at = doc["data"].index(hex(0x484480017fff8000))         # y = x * 7, assert y = 42
    if doc["data"][at:at+4] != [hex(0x484480017fff8000), "0x7", hex(0x400680017fff7fff), "0x2a"]:
        raise AssertionError("the program has changed")
    doc["data"][at:at+4] = [hex(0x480680017fff8000), "0x6",             # [ap] = 6; ap++
                            hex(0x482680017ffd8000), hex(2**64-3)]      # [ap] = output_ptr + 2^64 - 3; ap++
    doc["data"] += 300*["0x0"]
    return json.dumps(doc).encode()


def unpadded():
    """The rows, cells and public cells for STWO, as the Python command gets them."""
    n = 0
    for name in ("proof", "proof_output", "proof_blake", "proof_qm31", "proof_elsewhere", "proof_no_ecop",
                 "proof_stwo"):
        raw = (BASE / "bench" / (name + ".json")).read_bytes()
        layout = "stwo_no_ecop" if name == "proof_no_ecop" else "all_cairo_stwo"
        expected = run(json.loads(raw), layout=layout, proof=True, padding=False)
        args = ["--proof", "--no-padding", "--layout", layout, "--steps", str(expected["steps"])]
        result = json.loads(invoke(raw, *args))
        for value in result["output"]:
            if value and "felt" in value:
                value["felt"] = str(int(value["felt"], 16))
        if set(result) != {"steps", "output", "return_base", "registers", "sizes", "used"}:
            raise AssertionError((name, result))
        for key, value in result.items():
            if value != expected[key]:
                raise AssertionError((name, key, value, expected[key]))
        for engine in ([], ["--reference"]):
            if json.loads(invoke(raw, *args, *engine, "--public")) != expected["public"]:
                raise AssertionError((name, "public", engine))
            for mode in ("trace", "memory"):
                if invoke(raw, *args, *engine, "--"+mode) != expected[mode]:
                    raise AssertionError((name, mode, engine))
            n += 3
        for mode in ("--trace", "--memory", "--public"):
            invoke(raw, *args[:-1], str(expected["steps"]-1), mode, failure=True)
    invoke(raw, "--proof", "--no-padding", "--layout", "stwo_no_ecop", failure=True)
    invoke(raw, "--proof", "--no-padding", "--layout", "plain", failure=True)
    invoke(raw, "--proof", "--layout", "all_cairo_stwo", failure=True)
    raw = lost_pointer()
    ptr = json.loads(invoke(raw, "--proof", "--no-padding"))["output"]
    if ptr != [{"ptr": [2, 2**64-3]}]:
        raise AssertionError(ptr)
    for mode in ("--public", "--memory"):
        invoke(raw, "--proof", "--no-padding", mode, failure=True)
    return n


def main():
    n = unpadded()
    for name in ("output", "permissions", "proof", "proof_exact", "proof_offsets",
                 "proof_sparse", "proof_output"):
        raw = (BASE / "bench" / (name + ".json")).read_bytes()
        doc = json.loads(raw)
        proof = name.startswith("proof")
        layout = ("small" if doc["builtins"] else "plain") if proof else "all_cairo"
        expected = run(doc, layout=layout, proof=proof, fast=False, pie=not proof)
        args = (["--proof"] if proof else []) + ["--layout", layout, "--steps", str(expected["steps"])]
        result = json.loads(invoke(raw, *args))
        for value in result["output"]:
            if value and "felt" in value:
                value["felt"] = str(int(value["felt"], 16))
        for key, value in result.items():
            match = expected["public"][key] if key.startswith("rc_") else expected[key]
            if value != match:
                raise AssertionError((name, key, value, match))
        if not {"steps", "output", "return_base", "registers"} <= set(result):
            raise AssertionError((name, result))
        modes = [("trace", "trace"), ("memory", "memory")]
        if not proof:
            modes.append(("pie-memory", "raw"))
        for mode, field in modes:
            for engine in ([], ["--reference"]):
                if invoke(raw, *args, *engine, "--"+mode) != expected[field]:
                    raise AssertionError((name, mode, engine))
                n += 1
        invoke(raw, *args[:-1], str(expected["steps"]-1), "--trace", failure=True)
    raw = (BASE/"bench/output.json").read_bytes()
    for flags in (["--steps", "-1"], ["--steps", "2000001"], ["--steps", "1junk"],
                  ["--trace", "--memory"], ["--layout", "fake"], ["--proof", "--pie-memory"],
                  ["--no-padding"], ["--public"], ["--proof", "--public"], ["--public", "--trace"],
                  ["--proof", "--no-padding", "--pie-memory"]):
        invoke(raw, *flags, failure=True)
    doc = json.loads(raw)
    bad = list(invalid(doc))
    for x in bad:
        invoke(x, "--trace", failure=True)
    doc["unused"] = [True, False, None, {"escaped": "abc\n\t\"\u00e9", "value": -3.4e-20}]
    if invoke(json.dumps(doc).encode()) != invoke(raw):
        raise AssertionError("metadata changed execution")
    print(f"standalone C89 command passed 14 fixtures, {n} binary comparisons, "
          f"{len(bad)} malformed documents, budget and option guards")


if __name__ == "__main__":
    main()
