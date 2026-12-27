"""Check four paired Perseverance comparisons offline.

Read before-{100,200}-{1,4}-N.json and after-... from a directory, or
the same raw window.py reports packed with --pack. N starts at one.
The mean Rust/C speedup must exceed 8 and each row must reach twice
its published speedup. Exit 1 if a target is missed, 2 for invalid data.
"""
import argparse
import json
from pathlib import Path
from statistics import fmean, median

from acceptance import ROOT, require
from rpc import unique


PUBLISHED = Path(__file__).resolve().parent / "results/speed"
WINDOWS = {
    100: dict(classes=75, SUCCEEDED=279, REVERTED=95, events=1525, root=ROOT),
    200: dict(classes=83, SUCCEEDED=505, REVERTED=119, events=2562,
              root="0x5593d5f50c505fdc1d20808a4c5184facf60ea76b7aaa52d934a098a8f7ff7c"),
}
METRICS = {"candidate_ns", "rust_ns", "median_ms", "rust_ms", "speedup", "last_round_retries"}


def load(path):
    try:
        return json.loads(path.read_bytes(), object_pairs_hook=unique)
    except ValueError as error:
        raise ValueError(f"{path.name}: {error}") from error


def reports(path):
    if path.is_dir():
        return {p.name: load(p) for stage in ("before", "after")
                for p in sorted(path.glob(f"{stage}-*.json"))}
    return load(path)


def audit(extra, first, last):
    # window.py records only blocks with additional speculative reads.
    require(isinstance(extra, dict), "missing parallel read audit")
    for height, rounds in extra.items():
        require(isinstance(height, str) and height.isdecimal() and str(int(height)) == height
                and first <= int(height) <= last, "invalid read audit height")
        require(isinstance(rounds, list) and len(rounds) == 1 and
                isinstance(rounds[0], list) and len(rounds[0]) == 4 and
                all(type(n) is int and n >= 0 for n in rounds[0]) and any(rounds[0]),
                f"invalid read audit at {height}")


def sample(row, blocks, width):
    expected = dict(WINDOWS[blocks], first=20061000, last=20061000 + blocks - 1,
                    workers=width, rust_workers=width, chained_os=True, migration_checked=width == 1)
    fields = expected.keys() | METRICS
    if width == 4:
        fields.add("additional_rust_reads")
    require(isinstance(row, dict) and row.keys() == fields, "unexpected window.py fields")
    for key, value in expected.items():
        require(type(row[key]) is type(value) and row[key] == value, f"wrong {key}")
    if width == 4:
        audit(row["additional_rust_reads"], row["first"], row["last"])
    retries = row["last_round_retries"]
    require(type(retries) is int and 0 <= retries <= row["SUCCEEDED"] + row["REVERTED"]
            and (width == 4 or retries == 0), "invalid retry count")
    for name in ("candidate_ns", "rust_ns"):
        times = row[name]
        require(isinstance(times, list) and len(times) == 1 and
                type(times[0]) is int and times[0] > 0, f"expected one positive {name} clock")
    c, rust = row["candidate_ns"][0], row["rust_ns"][0]
    for key, value in (("median_ms", c / 1e6), ("rust_ms", rust / 1e6), ("speedup", rust / c)):
        require(type(row[key]) in (int, float) and row[key] == value, f"inconsistent {key}")
    return c, rust, retries


def summary(samples):
    c, rust, retries = map(median, zip(*samples))
    return dict(c_ms=c / 1e6, rust_ms=rust / 1e6, speedup=rust / c, median_retries=retries)


def observations(raw, stage, blocks, width, trials):
    for n in range(1, trials + 1):
        name = f"{stage}-{blocks}-{width}-{n}.json"
        require(name in raw, f"missing {name}")
        try:
            yield sample(raw[name], blocks, width)
        except ValueError as error:
            raise ValueError(f"{name}: {error}") from error


def score(raw, trials):
    require(type(trials) is int and trials > 0, "trials must be positive")
    require(isinstance(raw, dict) and len(raw) == 8 * trials, f"expected {8 * trials} reports")
    gate = load(PUBLISHED / "gate-v0.json")
    replay = load(PUBLISHED / "replay.json")
    require(gate["trials"] == 3, "wrong published trial count")
    rows = {}
    seen = set()
    for blocks, profile in ((100, gate["observations"]), (200, replay)):
        for width in (1, 4):
            key = f"{blocks}-{width}"
            prior = profile[f"perseverance-{width}"]
            require(len(prior) == 3, f"missing published trials for {key}")
            published = [sample(row, blocks, width) for row in prior]
            before = list(observations(raw, "before", blocks, width, trials))
            after = list(observations(raw, "after", blocks, width, trials))
            for c, rust, _ in published + before + after:
                require((c, rust) not in seen, f"repeated traversal clocks at {key}")
                seen.add((c, rust))
            row = dict(published=summary(published), before=summary(before), after=summary(after))
            # Rust/C divides medians. The C comparison pairs the two builds
            # by trial number, then takes the median of those ratios.
            row["paired_c_speedup"] = median(a[0] / b[0] for a, b in zip(before, after, strict=True))
            row["vs_published"] = row["after"]["speedup"] / row["published"]["speedup"]
            row["doubled"] = row["vs_published"] >= 2
            rows[key] = row
    means = {stage: fmean(row[stage]["speedup"] for row in rows.values())
             for stage in ("published", "before", "after")}
    above = means["after"] > 8
    doubled = all(row["doubled"] for row in rows.values())
    return dict(trials=trials, rows=rows, mean_speedup=means, above_8x=above,
                doubled_all=doubled, passed=above and doubled)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="trial directory or packed JSON file")
    parser.add_argument("--trials", type=int, default=3, help="fresh pairs per row (default 3)")
    parser.add_argument("--pack", type=Path, help="write all validated raw reports to a new file")
    args = parser.parse_args()
    try:
        raw = reports(args.source)
        result = score(raw, args.trials)
        if args.pack:
            with args.pack.open("x") as out:
                json.dump(raw, out, sort_keys=True, separators=(",", ":"))
                out.write("\n")
    except (OSError, ValueError, KeyError, TypeError, OverflowError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
    return int(not result["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
