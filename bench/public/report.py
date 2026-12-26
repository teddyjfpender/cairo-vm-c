#!/usr/bin/env python3
"""Turn the raw times of measure.py into the table and the chart of the README.

    report.py RESULT.json            print the table
    report.py RESULT.json --write    also write RESULT.md and docs/images/speed.svg
    report.py RESULT.json --check    fail when either file differs from the data
    report.py RESULT.json --against OTHER.json    fail when two batches differ
"""
import argparse
from html import escape
import json
import math
from pathlib import Path
from random import Random
from statistics import median
import sys

NOISE = 0.02
PAIRS = 20
ROOT = Path(__file__).resolve().parents[2]
SVG = ROOT / "docs/images/speed.svg"


def dump(result):
    """JSON with one line per list of pairs."""
    lists = {}

    def swap(x):
        if isinstance(x, dict):
            return {k: swap(v) for k, v in x.items()}
        if isinstance(x, list):
            lists[f"@{len(lists)}@"] = json.dumps(x, separators=(",", ":"))
            return f"@{len(lists) - 1}@"
        return x
    text = json.dumps(swap(result), indent=1)
    for key, value in lists.items():
        text = text.replace(f'"{key}"', value)
    return text + "\n"


def interval(values, rounds=10000):
    """95% bootstrap interval of the median. The fixed seed makes it repeatable."""
    rng = Random(1)
    n = len(values)
    middles = sorted(median(rng.choices(values, k=n)) for _ in range(rounds))
    return middles[int(rounds*0.025)], middles[int(rounds*0.975)]


def noise(workload):
    """How far each program is from a second copy of itself, as a fraction."""
    return max(abs(median(a/b for a, b in pairs) - 1) for pairs in workload["noise"].values())


def refusals(result):
    """For each build, the reasons why its numbers must not become a headline."""
    out = {}
    for build, data in result["builds"].items():
        out[build] = [f"{w['label']}: a program differs from itself by {noise(w):.1%}, more than {NOISE:.0%}"
                      for w in data["workloads"].values() if not noise(w) <= NOISE]
        few = min(len(w["pairs"]) for w in data["workloads"].values())
        if few < PAIRS:
            out[build].append(f"only {few} pairs, at least {PAIRS} are needed")
    return out


def summary(workload):
    """Times per call in microseconds, and Rust's time divided by C's within each pair."""
    pairs = workload["pairs"]
    scale = 1000 * workload["calls"]
    run = [rust/c for c, rust, _ in pairs]
    return dict(c=median(x[0] for x in pairs)/scale, rust=median(x[1] for x in pairs)/scale,
                run=median(run), low=interval(run)[0], high=interval(run)[1],
                call=median(x[2]/x[0] for x in pairs), noise=noise(workload))


def disagreements(a, b):
    """The calls whose ratio moved by more than the noise limit between two batches."""
    out = []
    for build, data in a["builds"].items():
        for name, w in data["workloads"].items():
            x, y = (summary(z)["run"] for z in (w, b["builds"][build]["workloads"][name]))
            if not abs(x/y - 1) <= NOISE:
                out.append(f"{build}, {w['label']}: {x:.2f} and {y:.2f} times as fast")
    return out


def time(us):
    return f"{us:.1f} µs" if us < 1000 else f"{us/1000:.2f} ms"


def text(result):
    m = result["machine"]
    lines = [f"Measured on {result['date']}: {result['where']}, {m['cpu']}, {m['system']} {m['kernel']}, "
             f"core {m['core']} of {m['cores']}, load {m['load_before']} at the start."]
    for build, reasons in refusals(result).items():
        data = result["builds"][build]
        rows = {k: (w, summary(w)) for k, w in data["workloads"].items()}
        lines += ["", f"## The {build} build", "",
                  f"* C: {data['cc']}, `{data['cflags']}`",
                  f"* Rust: {data['rustc']}, `{data['rustflags'] or 'no extra flags'}`, fat LTO", ""]
        if reasons:
            lines += ["**No headline from this run.** " + ". ".join(reasons) + ".", ""]
        else:
            ratios = [s["run"] for _, s in rows.values()]
            slow = [w["label"] for w, s in rows.values() if s["high"] < 1]
            slow = " C is slower on: " + ", ".join(slow) + "." if slow else ""
            lines += [f"**C ran these calls {min(ratios):.2f} to {max(ratios):.2f} times as fast as "
                      f"cairo-vm 4.0.0.{slow}** Each program differed from itself by at most "
                      f"{max(s['noise'] for _, s in rows.values()):.1%}.", ""]
        lines += ["| Call | Cairo steps | C | cairo-vm | Times as fast | 95% interval | "
                  "With Rust's set-up | Instructions, C | Instructions, cairo-vm | Noise |",
                  "| --- |" + " ---: |"*9]
        for w, s in rows.values():
            counts = w.get("instructions")
            counts = [f"{counts[x]:,}" for x in ("c", "rust")] if counts else ["not counted"]*2
            lines.append(f"| {w['label']} | {w['steps']:,} | {time(s['c'])} | {time(s['rust'])} | "
                         f"{s['run']:.2f} | {s['low']:.2f} to {s['high']:.2f} | {s['call']:.2f} | "
                         f"{counts[0]} | {counts[1]} | {s['noise']:.1%} |")
    return "\n".join(lines) + "\n"


STYLE = """
  .card { fill: #ffffff; stroke: #d9d9d9 }
  text { fill: #191919; font: 14px -apple-system, "Segoe UI", Helvetica, Arial, sans-serif }
  .title { font-size: 17px; font-weight: 600 }
  .soft { fill: #666666; font-size: 12px }
  .grid { stroke: #e6e6e6 }
  .one { stroke: #666666; stroke-width: 1.5; stroke-dasharray: 6 4 }
  .portable { fill: #257de0 }
  .tuned { fill: #f47230 }
  @media (prefers-color-scheme: dark) {
    .card { fill: #191919; stroke: #3a3a3a }
    text { fill: #efefef }
    .soft { fill: #9c9c9c }
    .grid { stroke: #333333 }
    .one { stroke: #9c9c9c }
    .portable { fill: #338ced }
    .tuned { fill: #e76624 }
  }
"""


def chart(result):
    """Bars of the median ratio. The card has its own background, so the text
    stays readable when GitHub's theme and the system's theme differ."""
    if any(refusals(result).values()):
        raise SystemExit("no chart: " + "; ".join(sum(refusals(result).values(), [])))
    builds = result["builds"]
    data = {b: {k: summary(w)["run"] for k, w in d["workloads"].items()} for b, d in builds.items()}
    labels = {k: w["label"] for k, w in builds["portable"]["workloads"].items()}
    names = sorted(labels, key=lambda k: -data["portable"][k])
    top = math.ceil(max(max(x.values()) for x in data.values()) + 0.3)
    left, right, y0, band, bar = 225, 690, 92, 50, 17
    bottom = y0 + band*len(names)

    def x(value):
        return round(left + (right - left)*value/top, 1)
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 760 {bottom + 88}" role="img" '
           'aria-labelledby="title desc">',
           '<title id="title">Speed of cairo-vm-c against cairo-vm 4.0.0</title>',
           '<desc id="desc">' + escape(". ".join(
               f"{labels[k]}: " + ", ".join(f"{b} {data[b][k]:.2f}" for b in data) for k in names)) + '.</desc>',
           f"<style>{STYLE}</style>",
           f'<rect class="card" x="0.5" y="0.5" width="759" height="{bottom + 87}" rx="8"/>',
           '<text class="title" x="24" y="34">Times as fast as the Rust VM, cairo-vm 4.0.0</text>']
    at = 24
    for b, words in (("portable", "Portable C89 build"), ("tuned", "Tuned x86-64-v3 build")):
        out += [f'<rect class="{b}" x="{at}" y="50" width="12" height="12" rx="2"/>',
                f'<text x="{at + 18}" y="61">{words}</text>']
        at += 170
    step = max(1, math.ceil(top/8))
    for n in range(0, top + 1, step):
        out += [f'<line class="grid" x1="{x(n)}" y1="{y0 - 8}" x2="{x(n)}" y2="{bottom}"/>',
                f'<text class="soft" x="{x(n)}" y="{bottom + 17}" text-anchor="middle">{n}×</text>']
    for i, k in enumerate(names):
        y = y0 + i*band
        out.append(f'<text x="{left - 12}" y="{y + 22}" text-anchor="end">{escape(labels[k])}</text>')
        for j, b in enumerate(data):
            top_y, end = y + j*(bar + 2), x(data[b][k])
            tip = end + 7
            if tip - 4 < x(1) < tip + 40:  # keep the number clear of the dashed line
                tip = x(1) + 7
            out += [f'<path class="{b}" d="M{left} {top_y}H{round(end - 4, 1)}a4 4 0 0 1 4 4v{bar - 8}'
                    f'a4 4 0 0 1 -4 4H{left}z"/>',
                    f'<text x="{round(tip, 1)}" y="{top_y + 13}">{data[b][k]:.2f}×</text>']
    m = result["machine"]
    worst = max(noise(w) for d in builds.values() for w in d["workloads"].values())
    out += [f'<line class="one" x1="{x(1)}" y1="{y0 - 8}" x2="{x(1)}" y2="{bottom}"/>',
            f'<text class="soft" x="{(left + right)//2}" y="{bottom + 35}" text-anchor="middle">'
            'Rust time divided by C time, without Rust\'s set-up of a call. Dashed: the same speed.</text>',
            f'<text class="soft" x="24" y="{bottom + 58}">{escape(result["where"])}, {escape(m["cpu"])}, '
            f'{result["date"]}. Median of {len(next(iter(builds["portable"]["workloads"].values()))["pairs"])} '
            f'pairs, noise up to {worst:.1%}.</text>',
            f'<text class="soft" x="24" y="{bottom + 74}">Source: make bench, raw times in '
            'bench/public/results.</text>', '</svg>']
    return "\n".join(out) + "\n"


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("result", type=Path)
    how = p.add_mutually_exclusive_group()
    how.add_argument("--write", action="store_true")
    how.add_argument("--check", action="store_true")
    how.add_argument("--against", type=Path, metavar="OTHER.json")
    args = p.parse_args()
    result = json.loads(args.result.read_text())
    if args.against:
        moved = disagreements(result, json.loads(args.against.read_text()))
        if moved:
            sys.exit(f"the two batches differ by more than {NOISE:.0%}:\n  " + "\n  ".join(moved))
        print(f"the two batches agree within {NOISE:.0%} on every call")
        return
    if not args.write and not args.check:
        print(text(result), end="")
        return
    for path, want in ((args.result.with_suffix(".md"), text(result)), (SVG, chart(result))):
        if args.write:
            path.write_text(want)
        elif not path.exists() or path.read_text() != want:
            sys.exit(f"{path} does not match {args.result}: run bench/public/report.py {args.result} --write")
        print("wrote" if args.write else "matches the data:", path)


if __name__ == "__main__":
    main()
