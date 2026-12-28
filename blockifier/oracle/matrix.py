"""Time several builds of rust/examples/window.rs on one window of real blocks.

The first build of a round is replayed against the block headers, as window.py does, and
every timed block of every build has to give exactly its receipts and changes. All builds
of a round stay resident and take turns at each height; the order moves on by one place
from height to height and from round to round. A round starts new processes and sessions.
`cpu_ns` is the CPU time of a whole process with all threads, `rss` its largest memory:
both include the reading of the classes, so compare them only between builds.
"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import subprocess
from statistics import median
from tempfile import TemporaryFile
from types import SimpleNamespace

from paired import observable



def peak(pid, usage=None):
    """The largest memory of a build in bytes. On Linux ru_maxrss still counts the driver from
    before exec, so read the kernel's own mark while the process lives."""
    if platform.system() == "Darwin":
        return usage and usage.ru_maxrss
    status = Path(f"/proc/{pid}/status").read_text() if usage is None else ""
    return next((int(x.split()[1]) * 1024 for x in status.splitlines() if x.startswith("VmHWM")), None)


def turns(names, start):
    start %= len(names)
    return names[start:] + names[:start]


def traverse(builds, capture, start):
    """One round. {name: dict(block_ns=[[ns of each repetition], ...], retries, cpu_ns, rss)}"""
    from window import check

    names, procs, out = list(builds), {}, {}
    try:
        for name in turns(names, start):
            procs[name] = proc = subprocess.Popen([builds[name]], text=True, stdin=subprocess.PIPE,
                                                  stdout=subprocess.PIPE)
            proc.stdin.writelines(capture[0])
            proc.stdin.flush()
            out[name] = dict(block_ns=[], retries=0)
        for i, (request, reference) in enumerate(capture[1:]):
            for name in turns(names, start + i):
                proc = procs[name]
                proc.stdin.write(request)
                proc.stdin.flush()
                line = proc.stdout.readline()
                check(line, (name, reference["number"], "no answer"))
                row = json.loads(line)
                check(observable(row) == observable(reference), (name, reference["number"], "differs"))
                check(row["workers"] == reference["workers"] and min(row["ns"]) > 0, (name, "profile"))
                out[name]["block_ns"].append(row["ns"])
                out[name]["retries"] += row["retries"]
        for name, proc in procs.items():
            rss = peak(proc.pid)       # its last answer is out: the peak is behind it
            proc.stdin.close()
            check(not proc.stdout.read(), (name, "extra output"))
            _, status, usage = os.wait4(proc.pid, 0)
            proc.returncode = os.waitstatus_to_exitcode(status)
            check(proc.returncode == 0, (name, "exit", proc.returncode))
            out[name].update(cpu_ns=round((usage.ru_utime + usage.ru_stime) * 1e9),
                             rss=rss or peak(proc.pid, usage))
    finally:
        for proc in procs.values():
            if proc.returncode is None:
                proc.kill()
    return out


def rank(values, percent=95):
    return sorted(values)[(percent * len(values) - 1) // 100]


def compact(row, cuts):
    """Totals of the first and of the repeated runs of each block, for each cut of the window."""
    first = [ns[0] for ns in row["block_ns"]]
    again = [round(sum(ns[1:]) / (len(ns) - 1)) for ns in row["block_ns"] if len(ns) > 1]
    out = {k: row[k] for k in ("retries", "cpu_ns", "rss")}
    for n in cuts:
        out[f"ns_{n}"] = sum(first[:n])
        out[f"p95_{n}"] = rank(first[:n])
        if again:
            out[f"again_{n}"] = sum(again[:n])
    return out


def measure(args):
    import window

    builds = dict(b.split("=", 1) for b in args.build)
    window.check(len(builds) == len(args.build), "two builds with one name")
    capture = []
    config = SimpleNamespace(oracle=args.oracle, fees=args.fees, exe=next(iter(builds.values())),
                             workers=args.workers, rounds=args.repeat, pair=False,
                             check_migration=False, chained_os=args.chained_os, capture_dir=None,
                             stream_classes=True, connected=None, span=args.span)
    table = window.native.new_table()
    window.check(table, "Pedersen table")
    try:
        reference = window.replay(config, table, capture)
    finally:
        window.native.free_table(table)
    count = reference["last"] - reference["first"] + 1
    window.check(len(capture) == count + 1, "incomplete window")
    for key in ("candidate_ns", "median_ms", "last_round_retries"):
        del reference[key]
    digests = {k: sha256(Path(v).read_bytes()).hexdigest() for k, v in builds.items()}
    cuts = sorted({c for c in (*args.cut, count) if c <= count})
    rounds = []
    for i in range(args.rounds):
        rounds.append({k: compact(v, cuts) for k, v in traverse(builds, capture, i).items()})
    window.check(digests == {k: sha256(Path(v).read_bytes()).hexdigest() for k, v in builds.items()},
                 "a build changed")
    return dict(reference=reference, repeat=args.repeat, sha256=digests, rounds=rounds)


def summary(report, base):
    """Medians, spread and the median of the ratios within a round: above 1 is faster than base."""
    rounds = report["rounds"]
    out = {}
    for name in rounds[0]:
        row = out[name] = {}
        for key in rounds[0][name]:
            values = [r[name][key] for r in rounds]
            row[key] = dict(median=median(values), low=min(values), high=max(values))
            if key.startswith(("ns_", "p95_", "again_", "cpu_")):
                ratios = [r[base][key] / r[name][key] for r in rounds]
                row[key].update(ratio=median(ratios), wins=sum(x > 1 for x in ratios))
    return out


def show(report, base):
    ref = report["reference"]
    print(f"{ref['first']}-{ref['last']}, {ref['workers']} workers, {len(report['rounds'])} rounds, "
          f"ratios against {base}")
    for name, row in summary(report, base).items():
        for key, v in row.items():
            unit = 1e6 if "ns" in key or key[:3] in ("p95", "aga") else 2**20 if key == "rss" else 1
            text = f"{v['median']/unit:10.2f} ({v['low']/unit:.2f}-{v['high']/unit:.2f})"
            if "ratio" in v:
                text += f"  {v['ratio']:.3f}x, faster in {v['wins']}"
            print(f"  {name:12} {key:10} {text}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fees", type=Path, help="hashes the classes: oracle/build.py builds it")
    parser.add_argument("--build", action="append", required=True, metavar="NAME=PROGRAM")
    where = parser.add_mutually_exclusive_group(required=True)
    where.add_argument("--oracle", type=Path, help="folder with the archive in fixtures/")
    where.add_argument("--span", type=Path, nargs=2, metavar=("MANIFEST", "DIRECTORY"))
    parser.add_argument("--workers", type=int, default=1)
    parser.add_argument("--rounds", type=int, default=7)
    parser.add_argument("--repeat", type=int, default=1,
                        help="times that each block runs in its session, from the same state")
    parser.add_argument("--cut", type=int, action="append", default=[],
                        help="also give the totals of the first so many blocks")
    parser.add_argument("--chained-os", action="store_true")
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    args.oracle = args.oracle or Path("-")
    result = measure(args)
    show(result, args.build[0].split("=", 1)[0])
    if args.json:
        args.json.write_text(json.dumps(result, separators=(",", ":")) + "\n")
