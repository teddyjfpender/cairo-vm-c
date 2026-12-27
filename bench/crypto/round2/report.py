"""Print paired ratios including controls, dispersion and slower results."""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent), str(HERE.parents[1])]
import live_instructions
from summary import table


def read(stem):
    return live_instructions.load(HERE / (stem + ".json"))


def report():
    for name, rows in (read("calls") | read("latest")).items():
        table("Full calls and kernels, " + name, rows["samples"])
    check = read("confirmation")
    current = read("latest")["current"]
    if any(check[k] != current[k] for k in ("libraries", "flags")):
        raise ValueError("confirmation used different binaries")
    table("Public contracts, confirmation", check["samples"])
    for stem in ("digest-pairs", "latest-digests"):
        controls = read(stem)
        for name in ("native", "scalar", "avx2"):
            table(f"Digest controls, {stem} / {name}", controls[name]["samples"])
    for name, setup in (read("setup") | read("latest-setup")).items():
        for j in range(len(setup["libraries"])-1):
            table(f"Table construction, {name} vs column {j}",
                  {key: [[run[j][i], run[-1][i]] for run in setup["samples"]]
                   for i, key in enumerate(setup["columns"])})
    profiles = {
        "original": ["../ic-base", "../ic-candidate", "ic-round2"],
        "integrated": ["onbase-product", "onbase-integrated"],
        "dictionary": ["onbase-product", "ic-final-2"],
        "prefix": ["ic-tip-base", "ic-tip-head"],
        "current": ["ic-tip-base", "ic-final-head"],
    }
    base = read("ic-tip-base")
    window = read("window")
    if [r["binary"] for r in window["current"][0]] != read("latest-setup")["current"]["libraries"]:
        raise ValueError("setup and replay used different binaries")
    if window.keys() != profiles.keys():
        raise ValueError("missing or unexpected block comparisons")
    for name, files in profiles.items():
        rows = window[name]
        checks = {"prefix": (0, 2), "current": (0, 4)}.get(name, (0,))
        expected = {"original": 3, "prefix": 6, "current": 8}.get(name, 2)
        if len(rows) != expected:
            raise ValueError((name, "incomplete window"))
        for i, row in enumerate(rows):
            if len(row) != len(files):
                raise ValueError((name, i, "missing engine"))
            for j, case in enumerate(row):
                if (case["journal"] != base["journal_sha256"] or
                        case["binary"] != rows[0][j]["binary"] or
                        case["roots"] != (i in checks)):
                    raise ValueError((name, i, j, "inconsistent replay"))
        counts = []
        for stem in files:
            profile = read(stem)
            live_instructions.validate(profile)
            for key in ("journal_sha256", "work", "blocks", "flags"):
                if profile[key] != base[key]:
                    raise ValueError((stem, key))
            counts.append(profile["estimated_instructions"])
        for j in range(len(files)-1):
            table(f"100-block replay, {name} vs column {j}",
                  {key: [[run[j][key], run[-1][key]] for run in rows]
                   for key in ("native", "host_cpu", "host_wall")})
            print(f"VM instruction estimate {counts[j]:,} → {counts[-1]:,}"
                  f" ({100*(counts[-1]/counts[j]-1):+.3f}%)")


if __name__ == "__main__":
    report()
