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


def main():
    n = 0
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
                  ["--trace", "--memory"], ["--layout", "fake"], ["--proof", "--pie-memory"]):
        invoke(raw, *flags, failure=True)
    doc = json.loads(raw)
    bad = list(invalid(doc))
    for x in bad:
        invoke(x, "--trace", failure=True)
    doc["unused"] = [True, False, None, {"escaped": "abc\n\t\"\u00e9", "value": -3.4e-20}]
    if invoke(json.dumps(doc).encode()) != invoke(raw):
        raise AssertionError("metadata changed execution")
    print(f"standalone C89 command passed 7 fixtures, {n} binary comparisons, "
          f"{len(bad)} malformed documents, budget and option guards")


if __name__ == "__main__":
    main()
