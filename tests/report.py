"""Exercise raw measurement checks independently of the VM and compilers."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
from report import read_suite, row, rows
from targets import evaluate, route_identity


def reject(fn, *args):
    try:
        fn(*args)
    except ValueError:
        return
    raise AssertionError(f"expected {fn.__name__} to reject input")


def main():
    # The ratio of medians and the median of ratios need not coincide.
    c, rust = [2, 3, 4], [20, 3, 8]
    args = ("test", "C", "ns", 1, c, rust, 3)
    assert row(*args)[3:7] == (3, 4, 8, 2)
    assert row(*args, paired=False)[6] == 8/3
    for bad in ([], [1, 2], [1, 2, -1], [1, 2, True], [1, 2, 0],
                [1, 2, float("nan")], [1, float("inf"), 3]):
        reject(row, *args[:4], bad, rust, 3)
    # Identical-input reuse or a large load-inclusive ratio cannot pass
    # as an improvement on ordinary fresh batches.
    samples = [("swaps/8", "C_repeat", "ms", 12, 14, 160, 12, 18),
               ("swaps/8", "C", "ms", 30, 32, 150, 5, 12),
               ("strk-unique", "C", "us/pay", 75, 80, 225, 3, 8)]
    assert list(evaluate(samples)) == [("swaps/8", "C", "ms", 30, 5, 35),
                                       ("strk-unique", "C", "us/pay", 75, 3, 80)]
    def group(time, receipt):
        return {"8": {"C": {"wall_ns": [time]}, "payments": [receipt]}}
    assert route_identity(group(1, 5)) == route_identity(group(2, 5))
    assert route_identity(group(1, 5)) != route_identity(group(1, 6))
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        sample = {"C": {"wall_ns": c}, "Rust": {"wall_ns": rust},
                  "Rust_with_load": {"wall_ns": [40, 6, 16]}}
        raw = json.dumps(sample).encode()
        result = path / "signed.json"
        result.write_bytes(raw)
        digest = hashlib.sha256(raw).hexdigest()
        meta = {"samples": 3, "results_sha256": {"signed": digest}}
        manifest = path / "manifest.json"
        manifest.write_text(json.dumps(meta))
        item, = rows(*read_suite(path))
        assert item[6:] == (8/3, 16/3)
        result.write_bytes(raw + b" ")
        reject(read_suite, path)
        meta["results_sha256"] = {"../signed": digest}
        manifest.write_text(json.dumps(meta))
        reject(read_suite, path)
    print("timing statistics, sample bounds and manifest controls passed")


if __name__ == "__main__":
    main()
