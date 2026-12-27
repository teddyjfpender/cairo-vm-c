"""Check every reachable generator digit and every first-byte refusal."""
from pathlib import Path
import sys

from ec_oracle import add, check, G, neg, P, SHIFT, walk


def fixtures():
    # Exercise each reachable digit at its actual power of two, including
    # the truncated final row. Compare the entire output to a per-bit walk.
    powers = [G]
    for _ in range(251):
        powers.append(add(powers[-1], powers[-1]))
    for offset in range(0, 252, 8):
        for d in range(1, 256):
            m = d << offset
            if m >= P:
                break
            yield SHIFT + G + (m,), walk(SHIFT, powers, m)

    # Start with small signed multiples of G so that the expected answer
    # can be obtained by integer addition and a short affine lookup.
    points = {0: None}
    for k in range(1, 769):
        points[k] = add(points[k-1], G)
        points[-k] = neg(points[k])
    # A scalar below 256 is the final byte. A leading 1 above it makes
    # the low byte non-final, with all eight comparisons required.
    for m in range(512):
        # Include every starting value in [-255,255] that reaches
        # equal x on any visited bit, plus nearby successful examples.
        starts = {-255, 255, -1, 1}
        for initial in range(-255, 256):
            if not initial:
                continue
            s = initial
            for j in range(m.bit_length()):
                if abs(s) == 1 << j:
                    starts.update((initial-1, initial, initial+1))
                    break
                s += m & (1 << j)
        for initial in sorted(starts - {0}):
            s = initial
            for j in range(m.bit_length()):
                if abs(s) == 1 << j:
                    answer = None
                    break
                s += m & (1 << j)
            else:
                answer = points[s]
                if answer is None:
                    raise ValueError("unexpected point at infinity")
            yield points[initial] + G + (m,), answer


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit("pass one or more paths to libcvm.so")
    rows = list(fixtures())
    for path in sys.argv[1:]:
        check(Path(path), rows, [])
