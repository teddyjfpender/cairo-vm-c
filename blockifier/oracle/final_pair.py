"""The tables of final-pair.md, computed again from the stored samples.

    python3 -B oracle/final_pair.py results/speed/final-pair.json
"""
import argparse
import json
from pathlib import Path
from statistics import fmean, median

import matrix

HERE = Path(__file__).resolve().parent
GOAL_MEAN, GOAL_ROW = 8, 2


def spread(values, unit=1e6):
    return f"{median(values)/unit:.1f} ({min(values)/unit:.1f}-{max(values)/unit:.1f})"


def table(head, rows):
    print("| " + " | ".join(head) + " |")
    print("| --- |" + " ---: |" * (len(head) - 1))
    for row in rows:
        print("| " + " | ".join(map(str, row)) + " |")
    print()


def builds(data):
    for name, report in data.items():
        ref = report["reference"]
        rounds = report["rounds"]
        cuts = [k[3:] for k in rounds[0]["new-line"] if k.startswith("ns_")]
        print(f"**{name}**: {ref['first']}-{ref['last']}, {ref['workers']} workers, {len(rounds)} rounds\n")
        old = matrix.summary(report, "old-early")
        main = matrix.summary(report, "new-main")
        rows = []
        for build in rounds[0]:
            row = [build]
            for cut in cuts:
                key = f"again_{cut}" if f"again_{cut}" in rounds[0][build] else f"ns_{cut}"
                row += [spread([r[build][key] for r in rounds]),
                        f"{old[build][key]['ratio']:.3f}", f"{main[build][key]['ratio']:.3f}"]
            last = cuts[-1]
            row += [f"{old[build][f'p95_{last}']['median']/1e6:.2f}",
                    f"{old[build]['cpu_ns']['median']/1e6:.0f}", f"{old[build]['retries']['median']:g}",
                    f"{old[build]['rss']['median']/2**20:.0f}" if "rss" in old[build] else "-"]
            rows.append(row)
        head = ["Build"]
        for cut in cuts:
            head += [f"{cut} blocks, ms", "vs earlier pair", "vs host on main"]
        table(head + ["p95 ms", "process CPU ms", "retries", "RSS MiB"], rows)


def rust(rows):
    """[reference, vm, first block, workers, round, C ns, Rust ns, retries] per traversal."""
    groups = {}
    for ref, vm, first, workers, _, c, r, retries in rows:
        groups.setdefault((ref, first, workers, vm), []).append((c, r, retries))
    out, ratios = [], {}
    for (ref, first, workers, vm), samples in sorted(groups.items()):
        c, r, retries = zip(*samples)
        ratio = median(r) / median(c)
        ratios.setdefault((ref, vm), []).append(ratio)
        out.append([ref, first, workers, vm, len(samples), spread(c), spread(r), f"{ratio:.2f}",
                    f"{min(b/a for a, b in zip(c, r)):.2f}-{max(b/a for a, b in zip(c, r)):.2f}",
                    f"{median(retries):g}"])
    table(["Rust", "from block", "workers", "C on VM", "runs", "C ms", "Rust ms", "Rust/C", "range", "retries"], out)
    for (ref, vm), values in ratios.items():
        print(f"{ref}, VM {vm}: mean of {len(values)} ratios {fmean(values):.2f}")
    print()


def signed(rows):
    table(["Rust", "C on VM", "C ms", "Rust ms", "Rust/C"], [
        [r["rust"], r["vm"], spread(r["c"]), spread(r["r"]), f"{median(r['r'])/median(r['c']):.2f}"] for r in rows])


def work(rows):
    """CPU time inside a session, by phase."""
    phases = ("validation", "execution", "transfer")
    groups = {}
    for row in rows:
        groups.setdefault((row["first"], row["workers"], row["build"]), []).append(row["work"])
    out = []
    for key, samples in sorted(groups.items()):
        share = lambda f: f"{100 * median(f(s) / s['cpu_ns'] for s in samples):.1f}%"
        vm = lambda s: sum(s[p]["cpu_ns"] for p in (*phases, "other"))
        out.append([*key, len(samples), spread([s["cpu_ns"] for s in samples]),
                    *(share(lambda s, p=p: s[p]["cpu_ns"]) for p in phases),
                    share(lambda s: s["hash_cpu_ns"]),
                    share(lambda s: s["cpu_ns"] - vm(s) - s["hash_cpu_ns"])])
    table(["From block", "workers", "build", "runs", "session CPU ms", "validate", "execute", "fee transfer",
           "tx hash", "rest"], out)


def profile(rows):
    """[build, case, requested, active, round, cold ns, warm ns, retries, cpu ns, vm ns, hash ns]"""
    groups = {}
    for build, case, requested, active, _, *values in rows:
        groups.setdefault((case, requested, active, build), []).append(values)
    out = []
    for (case, requested, active, build), samples in sorted(groups.items()):
        cold, warm, retries, cpu, vm, hashing = zip(*samples)
        out.append([case, f"{requested}/{active}", build, spread(cold), spread(warm), f"{median(retries):g}",
                    spread(cpu), f"{100*median(a/b for a, b in zip(vm, cpu)):.0f}%",
                    f"{100*median(a/b for a, b in zip(hashing, cpu)):.0f}%"])
    table(["Block of 96", "workers asked/active", "build", "cold ms", "reused ms", "retries of 4 blocks",
           "CPU ms", "VM", "tx hash"], out)


def count(rows):
    """[flags, build, instructions in all sessions, digest of the outputs]"""
    base = {(kind, build): n for kind, build, n, _ in rows}
    table(["Flags", "build", "million instructions", "vs earlier pair", "vs host on main"], [
        [kind, build, f"{n/1e6:.1f}", f"{100*(n/base[kind, 'old-early']-1):+.2f}%",
         f"{100*(n/base[kind, 'new-main']-1):+.2f}%"] for kind, build, n, _ in rows])
    if len({digest for *_, digest in rows}) != 1:
        raise ValueError("the counted runs gave different outputs")


def allocator(rows):
    """[settings, workers, C ns, Rust ns], alternated on one machine"""
    groups = {}
    for settings, workers, c, r in rows:
        groups.setdefault((workers, settings), []).append((c, r))
    out = []
    for (workers, settings), samples in sorted(groups.items()):
        c, r = zip(*samples)
        out.append([settings, workers, len(c), spread(c), spread(r), f"{median(r)/median(c):.1f}"])
    table(["Allocator", "workers", "runs", "C ms", "Rust ms", "Rust/C"], out)


SECTIONS = dict(allocator=allocator, builds=builds, rust=rust, signed=signed, work=work, profile=profile, count=count)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("file", type=Path, nargs="?", default=HERE / "results/speed/final-pair.json")
    data = json.loads(parser.parse_args().file.read_bytes())
    for machine in data["machines"]:
        print(f"## {machine['name']}\n\n{machine['about']}\n")
        for name, show in SECTIONS.items():
            if name in machine:
                print(f"### {name}\n")
                show(machine[name])
