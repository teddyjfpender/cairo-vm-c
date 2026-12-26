"""Estimate dynamic instructions in all VM translation units, off the timing path.

For trusted local sources and fixtures on single-threaded Linux x86-64.
Each straight-line block contributes its Clang 19 assembly instruction
count on entry. Calls count once plus the instrumented callee if any.
Excludes assembler padding, PLT stubs, library dependencies and probes.
A successful journal and exact work totals are required, including nested
frames. These estimates do not measure retirement, cycles or elapsed time.
"""
import argparse
from contextlib import closing
import ctypes as c
from hashlib import sha256
import io
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve()
CC = "clang-19"
FLAGS = [CC, "-Iinclude", "-O3 -march=native -DCVM_USE_INT128",
         "-std=c89 -pedantic-errors -Wall -Wextra -Werror"]
SCHEMA = "clang19-vm-estimate/v1"
SCOPE = "VM assembly inside cvm_run_hinted excluding syscall callbacks"
EXCLUDES = "probes, padding, PLT stubs and external code"
CONTROLS = "79cee0420c4fa8f2bc4edea8e6e92fb5bcd79cf244984216cd0709077d20e08b"
ENVELOPES = "3a42f52dbbce075bb7d3d5d790ad5be07f785a473fe4a827467fcc8be827bad2"
JOURNALS = {
    "signed": "e94e9e460f306a16a6d695177f6cca8ba1a1719e2a49a4bc743533a73b47d18a",
    "window": "b8928275bd897d8070dbc58208b935b1d1523b33770b4268c54730af5fcf8e0e",
}
TOTALS = {
    "signed": dict(steps=814280, validation_steps=23016, frames=672, events=256,
                   writes=1408, syscalls=4944),
    "window": dict(steps=4113856, frames=3837, discarded=497, discarded_steps=484793,
                   reverts=95, transactions=374, events=1525, deployments=4, syscalls=28468),
}


def require(ok, why):
    if not ok:
        raise ValueError(why)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def checksum(value):
    wire = json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)
    return sha256(wire.encode()).hexdigest()


def snapshot(work, args):
    # A commit archive excludes uncommitted changes, build/ and stale objects.
    # For a separately exported source tree the commit is a caller-supplied label.
    paths = ("Makefile", "include/*.h", "src/*.c", "src/*.h", "tools/*.py",
             "bench/contracts/*.py", "bench/contracts/window_meter.c",
             "bench/contracts/routes.c", "bench/contracts/routes.h")
    if args.source:
        for pattern in paths:
            for src in args.source.glob(pattern):
                dst = work / src.relative_to(args.source)
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, dst)
    else:
        data = subprocess.check_output(["git", "archive", "--format=tar", args.commit, *paths],
                                       cwd=HERE.parents[1])
        with tarfile.open(fileobj=io.BytesIO(data)) as tf:
            require(all(m.isfile() or m.isdir() for m in tf), "non-regular source")
            tf.extractall(work, filter="data")
    manifest = {str(p.relative_to(work)): digest(p) for p in work.rglob("*") if p.is_file()}
    return checksum(manifest)


def instrument(assembly, module, functions):
    """Split Clang's AT&T output at labels and every control transfer.

    Fail closed on unfamiliar function boundaries, inline data, combined
    instructions, standalone prefixes, or instructions outside functions.
    """
    output = []
    name = None
    started = in_proc = False
    count = 0
    first = len(functions)
    for line in assembly.splitlines():
        s = line.partition("#")[0].strip()
        if s.endswith("@function"):
            match = re.fullmatch(r"\.type\s+([.\w]+),\s*@function", s)
            require(match and not name, f"unexpected function header {line}")
            name = match[1]
            key = f"{module}.{name}"
            require(key not in functions, f"duplicate function {key}")
            slot = len(functions)
            functions.append(key)
            length = 0
        elif s.endswith(":"):
            require(re.fullmatch(r"[.\w]+:", s), f"unexpected label {s}")
            if name and not started:
                require(s == name + ":", f"missing entry for {name}")
                started = True
            count = 0
        elif s == ".cfi_startproc":
            require(started and not in_proc, "unexpected CFI start")
            in_proc = True
        elif s == ".cfi_endproc":
            require(in_proc and length, f"incomplete function {name}")
            name = None
            started = in_proc = False
        elif s.startswith("."):
            if name:
                require(s.startswith((".cfi_", ".p2align", ".size")), f"unexpected directive {s}")
        elif s:
            require(in_proc and re.fullmatch(r"[a-z][a-z0-9]*(?:\s+[^;]*)?", s),
                    f"unexpected assembly {line}")
            op = s.split()[0]
            require(not op.startswith(("rep", "lock", "data16", "notrack", "bnd", "endbr")),
                    f"unsupported instruction prefix {op}")
            if not count:
                # No arithmetic flags or stack writes, including at labels
                # between a compare and its branch or between ADCs.
                target = f"ic_counts+{8*slot}(%rip)"
                pos = len(output) + 2
                output.extend(("\tmovq %rax, ic_saved(%rip)", f"\tmovq {target}, %rax", "",
                               f"\tmovq %rax, {target}", "\tmovq ic_saved(%rip), %rax"))
            count += 1
            length += 1
            output[pos] = f"\tleaq {count}(%rax), %rax"
            if op.startswith(("j", "call", "ret", "loop", "ud", "int", "iret", "sys",
                              "ljmp", "lcall", "lret", "xbegin", "xabort", "hlt")):
                count = 0
        output.append(line)
    require(not name and len(functions) > first, f"incomplete assembly for {module}")
    return "\n".join(output) + "\n"


def build(work, expected):
    """Build the original and the instrumented VM only inside work."""
    def run(*args):
        subprocess.run(args, check=True, cwd=work, stdout=subprocess.DEVNULL)

    compiler = subprocess.check_output([CC, "--version"], text=True).splitlines()
    require("clang version 19." in compiler[0] and compiler[1].startswith("Target: x86_64"),
            "requires x86-64 Clang 19")
    run("make", "-s", "-j1", "CC=" + CC, "CFLAGS=" + FLAGS[2],
        "build/window-meter.so", "build/routes.so")
    build_dir = work / "build"
    lib = build_dir / "libcvm.so"
    original = digest(lib)
    require(not expected or original == expected, "original library SHA-256 mismatch")
    require((build_dir / ".flags").read_text().splitlines() == FLAGS, "unexpected compiler flags")
    modules = sorted(p.stem for p in build_dir.glob("*.o"))
    require(modules == sorted(p.stem for p in (work / "src").glob("*.c")),
            "build does not cover every VM module")
    functions, objects = [], []
    options = " ".join(FLAGS[1:]).split() + ["-fPIC"]
    for name in modules:
        asm = build_dir / (name + ".s")
        obj = build_dir / (name + ".o")
        run(CC, *options, "-S", f"src/{name}.c", "-o", asm)
        # Reassemble with the same target (including native NOP selection)
        # and require byte identity before counting any instructions.
        check = build_dir / "check.o"
        run(CC, "-march=native", "-c", asm, "-o", check)
        require(check.read_bytes() == obj.read_bytes(), f"assembly differs for {name}")
        asm.write_text(instrument(asm.read_text(), name, functions))
        ic = build_dir / (name + ".ic.o")
        run(CC, "-march=native", "-c", asm, "-o", ic)
        objects.append(ic)
    helper = HERE.with_suffix(".c")
    run(CC, *options, f"-DIC_SIZE={len(functions)}", "-shared", helper, *objects, "-o", lib)
    return functions, dict(compiler=compiler[0], target=compiler[1].split()[1], flags=FLAGS,
                           translation_units=modules,
                           library_sha256=original, instrumented_sha256=digest(lib),
                           meter_sha256=digest(build_dir / "window-meter.so"),
                           routes_sha256=digest(build_dir / "routes.so"),
                           tool_sha256=digest(HERE), helper_sha256=digest(helper),
                           symbols_sha256=checksum(sorted(functions)))


def signed(s, args, start):
    args.traders = 32
    with closing(s.Market(args)) as market:
        rows = s.prepare(market)
        envelopes = s.digest(rows)
        require(envelopes == ENVELOPES, "signed input mismatch")
        receipts, final = s.reference(market)
        with closing(s.Host(market, args.constants)) as host:
            rejected = s.digest(s.controls(host, rows))
            require(rejected == CONTROLS, "rejected journal mismatch")
            start()
            log, totals, cache, _ = s.run(host, rows, receipts, final)
            return s.digest(log), totals, dict(cache=cache, controls_sha256=rejected,
                                               transactions_sha256=envelopes)


def window(s, args, start):
    w = s.window
    with closing(w.Window(args.fixtures, args.constants, True)) as win:
        journals = []
        cache = dict(entries=512, hits=0, misses=0)
        start()
        for expected, row in zip(range(20061000, 20061100), win.sweep(), strict=True):
            height, _, _, _, logs, stats = row
            for key in ("hits", "misses"):
                cache[key] += stats[key]
            require(height == expected, "out-of-order block")
            journals.append(s.digest([logs, [w.window_roots.diff(**d) for d in win.deltas]]))
        return s.digest(journals), win.totals, dict(blocks=len(journals), cache=cache)


def by_module(counts):
    modules = {}
    for name, n in counts.items():
        require(re.fullmatch(r"[a-z0-9_]+\.[.\w]+", name)
                and type(n) is int and 0 <= n < 2**64, "invalid function count")
        module = name.split(".", 1)[0]
        modules[module] = modules.get(module, 0) + n
    return modules


def validate(row):
    kind = row["workload"]
    require(row["profile"] == SCHEMA and row["scope"] == SCOPE and row["excludes"] == EXCLUDES,
            "unexpected estimate scope")
    require(kind in JOURNALS and row["journal_sha256"] == JOURNALS[kind], "journal mismatch")
    require(row["work"] == TOTALS[kind], "incomplete work")
    require(row["intervals"] == {k: TOTALS[kind][k] for k in ("steps", "frames", "syscalls")},
            "incomplete native intervals")
    cache = row["cache"]
    require(cache["entries"] == 512 and all(type(cache[k]) is int and cache[k] > 0
                                           for k in ("hits", "misses")), "inactive cache")
    if kind == "signed":
        require(row["controls_sha256"] == CONTROLS and row["transactions_sha256"] == ENVELOPES,
                "signed input or rejected journal mismatch")
    else:
        require(row["blocks"] == 100, "partial window")
    require(type(row["cpu"]) is int and row["cpu"] >= 0 and row["flags"] == FLAGS and
            "clang version 19." in row["compiler"] and row["target"].startswith("x86_64"),
            "invalid target or flags")
    require(re.fullmatch("[0-9a-f]{40}", row["commit"]) and
            row["provenance"] in ("caller-provided tree", "git archive"), "invalid source")
    for key in ("library", "instrumented", "source", "meter", "routes", "tool", "helper"):
        require(re.fullmatch("[0-9a-f]{64}", row[key + "_sha256"]), "missing metadata " + key)
    require(row["library_sha256"] != row["instrumented_sha256"], "identical libraries")
    counts = row["functions"]
    require(row["symbols_sha256"] == checksum(sorted(counts)), "missing function")
    modules = by_module(counts)
    require(sorted(modules) == row["translation_units"], "missing translation unit")
    require(modules == row["modules"] and counts.get("cpu.cvm_run_hinted", 0) > 0 and
            all(modules.get(k, 0) > 0 for k in ("cpu", "store", "felt")), "module mismatch")
    require(row["estimated_instructions"] == sum(modules.values()), "inconsistent estimate")
    require(row["sha256"] == checksum({k: v for k, v in row.items() if k != "sha256"}),
            "changed report")


def load(path):
    def unique(pairs):
        d = dict(pairs)
        require(len(d) == len(pairs), "duplicate key")
        return d
    return json.loads(path.read_text(), object_pairs_hook=unique)


def compare(rows, timings=None):
    require([r["workload"] for r in rows] == ["window", "signed"] * 2, "missing or reordered runs")
    for row in rows:
        validate(row)
        for k in ("compiler", "flags", "cpu", "target", "tool_sha256", "helper_sha256"):
            require(row[k] == rows[0][k], "changed build or profiling environment " + k)
    for label, w, s in (("before", rows[0], rows[1]), ("after", rows[2], rows[3])):
        for key in ("commit", "provenance", "source_sha256", "translation_units",
                    "library_sha256", "meter_sha256",
                    "routes_sha256", "instrumented_sha256", "symbols_sha256"):
            require(w[key] == s[key], "mismatched " + key)
        if timings is not None:
            require(w["commit"] == timings[label]["commit"] and
                    w["library_sha256"] == timings[label]["library"], "different timing build")
    require(rows[0]["commit"] != rows[2]["commit"] and
            rows[0]["library_sha256"] != rows[2]["library_sha256"], "same revision or library")


def check_reports():
    p = argparse.ArgumentParser(description="Check before-window, before-signed, after-window, "
                                "after-signed estimates, in that order.")
    p.add_argument("reports", nargs=4, type=Path)
    p.add_argument("--timings", type=Path, help="also match the commits and libraries in loop.json")
    args = p.parse_args(sys.argv[2:])
    rows = [load(f) for f in args.reports]
    compare(rows, load(args.timings) if args.timings else None)
    for row in rows:
        steps = row["work"]["steps"]
        print(row["commit"][:8], row["workload"], "estimated instructions/step",
              f'cpu={row["modules"]["cpu"]/steps:.2f}',
              f'vm={row["estimated_instructions"]/steps:.2f}')


def profile(work, args, functions):
    sys.path.insert(0, str(work / "bench/contracts"))
    import signed_swaps as s
    lib = s.vm.lib
    require(s.window.ROOT == work and Path(lib._name) == work / "build/libcvm.so",
            "wrong library or imported driver")
    run = lib.ic_run
    meter = c.CDLL(str(work / "build/window-meter.so"))
    require(c.cast(meter.ic_run, c.c_void_p).value == c.cast(run, c.c_void_p).value,
            "meter loaded a different library")
    run.argtypes, run.restype = s.window.casm.run.argtypes, s.window.casm.run.restype

    def start():
        # Both drivers look up casm.run on entry to every measured frame.
        # Leave installation, controls and reference calls unmeasured.
        s.window.casm.run = run

    execute = signed if args.workload == "signed" else window
    journal, totals, extra = execute(s, args, start)
    values = (c.c_ulong * (3 + len(functions)))()
    lib.ic_read.argtypes = [c.POINTER(c.c_ulong), c.c_size_t]
    require(lib.ic_read(values, len(values)) == 1, "invalid counter state")
    intervals = dict(zip(("frames", "steps", "syscalls"), values[:3], strict=True))
    counts = dict(zip(functions, values[3:], strict=True))
    return dict(intervals=intervals, journal_sha256=journal, work=dict(totals), functions=counts,
                estimated_instructions=sum(counts.values()), modules=by_module(counts), **extra)


def main():
    if sys.argv[1:2] == ["check"]:
        return check_reports()
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("workload", choices=JOURNALS)
    p.add_argument("--commit", required=True, help="full git revision of the VM")
    p.add_argument("--source", type=Path, help="instead use this trusted exported cairo-vm-c tree")
    p.add_argument("--library-sha256", help="require this digest of the uninstrumented rebuild")
    p.add_argument("--cpu", required=True, type=int)
    p.add_argument("--constants", required=True, type=Path)
    p.add_argument("--fixtures", type=Path, help="window fixture directory")
    p.add_argument("--artifacts", type=Path, help="signed Ekubo release directory")
    p.add_argument("--openzeppelin", type=Path)
    p.add_argument("--account", type=Path)
    p.add_argument("--json", type=Path, help="write a new file instead of stdout")
    args = p.parse_args()
    if not re.fullmatch("[0-9a-f]{40}", args.commit):
        p.error("use a full lowercase commit id")
    if args.library_sha256 is not None and not re.fullmatch("[0-9a-f]{64}", args.library_sha256):
        p.error("invalid SHA-256 digest")
    if args.workload == "signed" and not (args.artifacts and args.openzeppelin and args.account):
        p.error("signed requires --artifacts, --openzeppelin and --account")
    if args.workload == "window" and not args.fixtures:
        p.error("window requires --fixtures")
    if args.json and os.path.lexists(args.json):
        p.error("choose a new JSON file")
    if sys.platform != "linux" or platform.machine() != "x86_64" or c.sizeof(c.c_ulong) != 8:
        p.error("requires Linux x86-64 LP64")
    if args.cpu not in os.sched_getaffinity(0):
        p.error("choose an allowed CPU")
    os.sched_setaffinity(0, {args.cpu})
    with TemporaryDirectory() as tmp:
        work = Path(tmp).resolve()
        source = snapshot(work, args)
        functions, meta = build(work, args.library_sha256)
        counts = profile(work, args, functions)
        report = dict(profile=SCHEMA, workload=args.workload, cpu=args.cpu,
                      commit=args.commit, source_sha256=source,
                      provenance="caller-provided tree" if args.source else "git archive",
                      scope=SCOPE, excludes=EXCLUDES, **meta, **counts)
        report["sha256"] = checksum(report)
        validate(report)
    output = json.dumps(report, indent=2, sort_keys=True)
    if args.json:
        with args.json.open("x") as f:
            print(output, file=f)
    else:
        print(output)


if __name__ == "__main__":
    main()
