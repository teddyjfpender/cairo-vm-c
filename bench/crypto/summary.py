"""Print medians and dispersion for all paired calls and block replays."""
import json
from pathlib import Path
from statistics import median, quantiles
import sys


def table(title, samples):
    print(f"\n{title}\n{'workload':28} {'n':>3} {'base ns':>15} {'new ns':>15}  "
          " speed    p25    p75  >2% slower")
    for name, pairs in sorted(samples.items()):
        before, after = zip(*pairs, strict=True)
        base = f"{median(before):,.1f}" if before[0] is not None else "-"
        line = f"{name:28} {len(pairs):3} {base:>15} {median(after):15,.1f}"
        if before[0] is None:
            print(line)
            continue
        ratios = [a/b for a, b in pairs]
        low, speed, high = quantiles(ratios, n=4, method="inclusive")
        print(f"{line} {speed:6.3f} {low:6.3f} {high:6.3f}  "
              f"{'yes' if 1/speed > 1.02 else ''}")


def main():
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("results.json")
    data = json.loads(path.read_bytes())
    for name, runs in data["calls"].items():
        table(name, runs["samples"])
    table("Controls, BLAKE2s before/after and byte APIs without/with SIMD",
          data["controls"]["samples"])
    for name, rows in data["window"].items():
        table("100-block replay, " + name,
              {key: [[a[key], b[key]] for a, b in rows]
               for key in ("native", "host_cpu", "host_wall")})


if __name__ == "__main__":
    main()
