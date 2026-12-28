"""Compare actual guest work per completed call, including reverted branches.

Run python3 -B blood/stack/diagnostics/check.py with the signed benchmark's
build tools. Allow a few GiB in TMPDIR for a clean Cargo build. All peers run
with zero timed rounds. The original sources and benchmark binaries stay intact.
"""
import gzip
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PY = [sys.executable, "-B"]
COLS = ("calls", "steps", "syscalls", "range_check", "ec_op", "pedersen", "poseidon")
EXPECTED = {
    3: (12, 3540, 67, 243, 9, 21, 0),
    128: (574, 200542, 3769, 14061, 384, 1224, 0),
}


def edit(path, anchor, replacement):
    text = path.read_text()
    if text.count(anchor) != 1:
        raise ValueError(f"update diagnostic hook in {path.name}: {anchor}")
    path.write_text(text.replace(anchor, replacement))


def build_rust(tmp, env):
    # Build the pinned peer and signer in isolation. Ask Cargo for the exact
    # resolved source, including when the user has a custom registry location.
    subprocess.run(["sh", "blood/stack/rust/build-block.sh"], cwd=tmp, env=env, check=True)
    manifest = ["--manifest-path", "build/block-rust/Cargo.toml"]
    host = next(s.split()[1] for s in subprocess.check_output(
        ["rustc", "-vV"], text=True).splitlines() if s.startswith("host:"))
    meta = json.loads(subprocess.check_output(
        ["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", host,
         *manifest], cwd=tmp, env=env))
    package, = [p for p in meta["packages"] if p["name"] == "blockifier"]
    source = tmp / "metered"
    shutil.copytree(Path(package["manifest_path"]).parent, source)
    # Capture each VM's own instances before Blockifier charges OS resources
    # and aggregates inner calls. Reverted calls may disappear from CallInfo.
    anchor = "runner.get_execution_resources().map_err(VirtualMachineError::RunnerError)?;"
    edit(source / "src/execution/entry_point_execution.rs", anchor, anchor + """
    let raw = &vm_resources_without_inner_calls;
    let count = |name| raw.builtin_instance_counter.get(&name).copied().unwrap_or(0);
    let base = &syscall_handler.base;
    eprintln!("work {} {} {} {} {} {} {}",
        u64::try_from(base.context.tx_context.tx_info.nonce().0).unwrap(),
        raw.n_steps, base.syscalls_usage.values().map(|x| x.call_count).sum::<usize>(),
        count(BuiltinName::range_check), count(BuiltinName::ec_op),
        count(BuiltinName::pedersen), count(BuiltinName::poseidon));""")
    subprocess.run(["cargo", "build", "--offline", "--release", *manifest,
                    "--config", 'patch.crates-io.blockifier.path="metered"',
                    "--bin", "block-peer"], cwd=tmp, env=env, check=True)
    return tmp / "target/release/block-peer"


def build_c(tmp):
    # The receipt's fee resources exclude the fee transfer. Inspect the VM's
    # complete call records instead and preserve the tree for postorder.
    path = tmp / "blockifier/call.c"
    edit(path, '#include "execute_internal.h"', '#include <stdio.h>\n#include "execute_internal.h"')
    anchor = "to->steps = from->own.steps;"
    edit(path, anchor, anchor + r"""
        {
            const CvmWord *b = from->own.builtins;
            unsigned long sys = 0;
            for (k = 0; k < from->own.syscall_count; ++k) sys += from->own.syscalls[k].count;
            if (from->own.builtin_count <= CVM_EC_OP) return 0;
            fprintf(stderr,"work %lu %lu %lu %lu %lu %lu %lu %ld\n",
                    e->input->tx.nonce.limb[0],(unsigned long)to->steps,sys,
                    b[CVM_RANGE128],b[CVM_EC_OP],b[CVM_PEDERSEN],b[CVM_POSEIDON],
                    to->parent == BF_ROOT ? -1L : (long)to->parent);
        }""")
    subprocess.run(["make", "-s", "-j4", "-C", "blockifier", "CVM=..", "all"],
                   cwd=tmp, check=True)


def build_blood(tmp, env):
    src = tmp / "blood"
    calls = src / "calls.blood"
    system = src / "system.blood"
    edit(calls, "priv struct Host {", "priv struct Host {\n    work: Vec<[u64; 7]>")
    edit(src / "blockifier.blood", "Host { roots:", "Host { work: [], roots:")
    for name in ("blockifier_tests", "genesis", "modern"):
        edit(src / (name + ".blood"), "Host { sender:", "Host { work: [], sender:")
    edit(calls, "priv struct Frame {", """priv struct Frame {
    ticks: u64 = 0, requests: u64 = 0""")
    edit(system, "h.syscalls += 1", "h.syscalls += 1\n    f.requests += 1")
    # A single dispatch can execute multiple steps. Exclude nested calls.
    edit(system, "h.steps +=", "let before = h.steps\n        h.steps +=")
    edit(system, "    }\n    finish_call(", "        f.ticks += h.steps - before\n    }\n    finish_call(")
    edit(calls, "let n = f.entry.n", """let n = f.entry.n
    let prev = [h.ranges, h.ec, h.hashes, h.permutations]""")
    anchor = "let gas = narrow(vm.cells[ap - 5])?"
    edit(calls, anchor, """h.work.push([h.nonce, f.ticks, f.requests, h.ranges - prev[0],
                 h.ec - prev[1], h.hashes - prev[2], h.permutations - prev[3]])
    """ + anchor)
    anchor = "verify_ledger(h, t, rs)?"
    edit(src / "signed.blood", anchor, anchor + """
                for row in h.work {
                    std.sys.Stdio.eprintln("work ${row[0]} ${row[1]} ${row[2]} ${row[3]} ${row[4]} ${row[5]} ${row[6]}")
                }""")
    subprocess.run(["blood", "build", "--release", "--opt", "3", "-o", tmp / "peer"],
                   cwd=src, env=env, check=True)


def postorder(rows):
    # C enumerates parents first. Rust and Blood finish children first.
    children = {-1: []}
    for i, row in enumerate(rows):
        children[row[-1]].append(i)
        children[i] = []

    def visit(parent):
        for i in children[parent]:
            yield from visit(i)
            yield rows[i][:-1]

    return list(visit(-1))


def run(tmp, name, command, n):
    proc = subprocess.run(command, cwd=tmp, capture_output=True, text=True)
    if proc.returncode:
        sys.stderr.write(proc.stderr)
        proc.check_returncode()
    receipts = [json.loads(line) for line in proc.stdout.splitlines()]
    if len(receipts) != n + 1 or receipts[-1]["nonce"] != n:
        raise ValueError(f"{name}: incomplete block")
    calls = [[] for _ in range(n)]
    for line in proc.stderr.splitlines():
        if not line.startswith("work "):
            raise ValueError(f"{name}: unexpected diagnostic {line}")
        i, *values = map(int, line.split()[1:])
        if not 0 <= i < n or len(values) != 6 + (name == "c"):
            raise ValueError(f"{name}: bad work row {line}")
        calls[i].append(values)
    if name == "c":
        calls = [postorder(rows) for rows in calls]
    return receipts, calls


def check(tmp, rust, n, wide=False):
    corpus = tmp / "block.words"
    mode = ["wide"] if wide else []
    corpus.write_bytes(subprocess.check_output([tmp / "build/sign-block", str(n), *mode]))
    receipts, calls = run(tmp, "rust", [rust, "account.json", "token.json", corpus, "0"], n)
    peers = {"c": [*PY, "blood/stack/c/run.py", "--corpus", corpus]}
    for mode in ("fast", "ref"):
        peers[mode] = [tmp / "peer", "signed", "image.words", "0", mode, corpus]
    for name, command in peers.items():
        observed, work = run(tmp, name, command, n)
        for i, (got, expected) in enumerate(zip(observed, receipts, strict=True)):
            if got != expected:
                raise ValueError(f"{name}: receipt/ledger {i}: {got} != {expected}")
        for i, (got, expected) in enumerate(zip(work, calls, strict=True)):
            if got != expected:
                raise ValueError(f"{name}: transaction {i}: {got} != {expected}")
    flat = [row for tx in calls for row in tx]
    totals = (len(flat), *map(sum, zip(*flat, strict=True)))
    if totals != EXPECTED[n]:
        raise ValueError(f"unexpected total work: {totals} != {EXPECTED[n]}")
    label = "wide" if wide else "single recipient"
    print(f"{n} transactions ({label}) matched for Rust, C and both Blood modes",
          dict(zip(COLS, totals, strict=True)))


def main():
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory).resolve()
        # CVM follows make -C blockifier's convention for relative paths.
        vm = (ROOT / "blockifier" / os.environ.get("CVM", "..")).resolve()
        for name in ("blockifier", "src", "include", "examples", "blood"):
            base = ROOT if name in ("blood", "blockifier") else vm
            shutil.copytree(base / name, tmp / name,
                            ignore=shutil.ignore_patterns("build", "target", "results", "__pycache__"))
        shutil.copy(vm / "Makefile", tmp)
        # The VM install target reads its pkg-config version from this file.
        (tmp / "bindings/rust").mkdir(parents=True)
        shutil.copy(vm / "bindings/rust/Cargo.toml", tmp / "bindings/rust")
        # prepare.py verifies both SHA-256 digests on the decompressed CASM.
        subprocess.run([*PY, "blood/stack/prepare.py", "image.words"], cwd=tmp, check=True)
        for name in ("account", "token"):
            path = tmp / "blockifier/signed" / f"{name}.casm.json.gz"
            (tmp / f"{name}.json").write_bytes(gzip.decompress(path.read_bytes()))
        env = dict(os.environ, CARGO_TARGET_DIR=str(tmp / "target"),
                   XDG_CACHE_HOME=str(tmp / "cache"))
        env.setdefault("CARGO_BUILD_JOBS", "4")
        env.setdefault("RUSTFLAGS", "")
        build_c(tmp)
        build_blood(tmp, env)
        rust = build_rust(tmp, env)
        for n in EXPECTED:
            check(tmp, rust, n)
        check(tmp, rust, 128, wide=True)


if __name__ == "__main__":
    main()
