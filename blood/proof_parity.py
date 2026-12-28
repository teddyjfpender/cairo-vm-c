"""Compare Blood witness bytes to the checked C plain-layout proof runner."""

from pathlib import Path
from random import Random
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from run import P, run


def cases():
    push = 0x480680017fff8000
    jump = 0x010780017fff7fff
    # AP-relative indirect copy through the initial 1:2 pointer, FP-based
    # reads of the initial cells, and repeated equal operations.
    yield []
    yield [0x48007ffe7ffe8000]
    yield [0x480a7ffe7fff8000]
    for n in (1, 2, 3, 4, 7, 31, 63, 127, 252):
        yield [push, 2, push, 3] + [0x48307ffe7fff8000] * n
    # PC-relative call over a branch to a returning function.
    yield [0x1104800180018000, 4, jump, 5, push, 5, 0x208b7fff7fff7ffe]
    rng = Random(47)
    for i in range(96):
        # Write out of order, leave gaps and sometimes fill one at AP.
        offsets = rng.sample(range(1, 240), rng.randrange(1, 13))
        code = []
        for offset in offsets:
            code.extend([0x400680017fff8000 + offset, rng.randrange(P)])
        if i % 3 == 1:
            code.append(0x480a7ffe7fff8000)
        if i % 3 == 2:
            code.extend([push, 7])
        yield code
    for gap in (4, 7, 8, 9, 16, 31, 63, 127, 251):
        yield [0x040780017fff7fff, gap, push, 7]


def main():
    count = 0
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / "proof.words"
        for body in cases():
            code = list(map(hex, [*body, 0x010780017fff7fff, 0]))
            doc = dict(prime=hex(P), hints={}, data=code, builtins=[], identifiers={
                "__main__.__start__": {"pc": 0}, "__main__.__end__": {"pc": len(body)}})
            expected = run(doc, budget=512, layout="plain", fast=False, proof=True)["trace"]
            path.write_text("\n".join(code) + "\n")
            n = len(expected) // 24
            for mode in ("fast", "ref"):
                args = [ROOT / "build/blood-vm", "witness", path, str(n), "1024", "padded", mode]
                if subprocess.check_output(args, timeout=10) != expected:
                    raise AssertionError((mode, body))
                # No partial output if a row or the power-of-two tail does not fit.
                args[3] = str(n-1)
                bad = subprocess.run(args, capture_output=True, timeout=10)
                if bad.returncode != 2 or bad.stdout:
                    raise AssertionError((mode, n-1, body))
            count += 1
    print(f"{count} plain proof traces and short buffers matched in both modes")


if __name__ == "__main__":
    main()
