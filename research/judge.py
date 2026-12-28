#!/usr/bin/env python3
"""The judge of speed research. Is the library faster, and is everything else the same?

    make judge                       judge your changes against origin/main
    make judge BASE=origin/x         against another commit
    make judge SEED=0x1f ONLY=oracle one step again, with the same inputs

Six stages run in order and the first failure stops them. Only src/, one entry in
research/log/ and new proofs in research/proofs/ come from you. The judge itself and all
that it needs come from the base, whatever your copy says. research/README.md is the guide.
"""
import argparse
from collections import namedtuple
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wording  # noqa: E402

HERE = Path(__file__).resolve().parent
SOURCE = re.compile(r"src/[a-z0-9_]+\.[ch]")
LOG = re.compile(r"research/log/[\w.-]+\.md")
PROOF = re.compile(r"research/proofs/[A-Z]\w*\.lean")
FREE = re.compile(r"docs/.*|README\.md")            # nothing here reads them
FIELDS = ("Idea", "Prediction", "Result", "Reason")
SCORED = "gcc x86_64"                               # one compiler and CPU decide the score
Change = namedtuple("Change", "mode path status")


class Refused(Exception):
    def __init__(self, what, todo):
        self.what, self.todo = what, todo


def git(root, *args, text=True):
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=text).stdout


def changes(root, base, head):
    """What differs from the base: in a commit, or in the files as they lie there."""
    fields = git(root, "diff", "--raw", "-z", "--no-renames", "--no-abbrev", base, *([head] if head else [])).split("\0")
    found = [Change(meta.split()[1], path, meta.split()[4]) for meta, path in zip(fields[::2], fields[1::2])]
    if not head:
        for path in filter(None, git(root, "ls-files", "-z", "--others", "--exclude-standard").split("\0")):
            link = (root / path).is_symlink()
            found.append(Change("120000" if link else "100644", path, "A"))
    return found


class Judge:
    def __init__(self, args):
        self.root = Path(args.root).resolve()
        self.change, self.head = args.change, args.head
        self.base = git(self.root, "rev-parse", args.base + "^{commit}").strip()
        self.seed = args.seed or "0x" + os.urandom(8).hex()
        self.work = Path(args.work).resolve() if args.work else self.root / "build/judge"
        self.tree, self.old = self.work / "tree", self.work / "base"
        self.compilers = args.cc.split(",")
        self.jobs = str(args.jobs)

    # ---- Files and commands ----

    def read(self, path):
        if self.head:
            return git(self.root, "show", f"{self.head}:{path}", text=False)
        return (self.root / path).read_bytes()

    def export(self, commit):
        """{path: (mode, content)} of a commit."""
        found = {}
        entries = [x.split("\t", 1) for x in git(self.root, "ls-tree", "-rz", commit).split("\0") if x]
        ids = [meta.split()[2] for meta, _ in entries]
        blob = subprocess.run(["git", "-C", str(self.root), "cat-file", "--batch"], input="\n".join(ids).encode(),
                              check=True, capture_output=True).stdout
        at = 0
        for meta, path in entries:
            end = blob.index(b"\n", at)
            size = int(blob[at:end].split()[2])
            found[path] = meta.split()[0], blob[end+1:end+1+size]
            at = end + 2 + size
        return found

    def place(self, folder, files):
        """Make the folder hold exactly these files and its own build/. Only what differs is
        written, so that make sees what is new."""
        folder.mkdir(parents=True, exist_ok=True)
        time.sleep(1.1)     # some versions of make see only whole seconds
        for path in folder.rglob("*"):
            name = path.relative_to(folder).as_posix()
            if not name.startswith("build") and not path.is_dir() and name not in files:
                path.unlink()
        for name, (mode, data) in files.items():
            path = folder / name
            if path.is_file() and path.read_bytes() == data:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            path.chmod(0o755 if mode == "100755" else 0o644)
        (folder / "build").mkdir(exist_ok=True)
        for tools in (self.root / "build/tools", HERE.parent / "build/tools"):
            if tools.is_dir() and not (folder / "build/tools").exists():
                (folder / "build/tools").symlink_to(tools)

    def prepare(self):
        """tree: the judge, tests and definitions of the base with your sources.
        base: the same with the old sources, to compare costs."""
        base = self.export(self.base)
        found = changes(self.root, self.base, self.head)
        if not self.change:
            found = [c for c in found if any(r.fullmatch(c.path) for r in (SOURCE, LOG, PROOF))]
        files = dict(base)
        for mode, path, status in found:
            files.pop(path, None)
            if status != "D" and mode in ("100644", "100755"):
                files[path] = mode, self.read(path)
        self.place(self.tree, files)
        code = ("src/", "include/")
        old = {p: x for p, x in files.items() if not p.startswith(code)}
        self.place(self.old, {**old, **{p: x for p, x in base.items() if p.startswith(code)}})

    def environment(self):
        """Nothing from outside changes a build or a tool, only where programs are."""
        keep = ("PATH", "HOME", "TMPDIR", "LANG", "USER", "JAVA_HOME", "CARGO_HOME", "RUSTUP_HOME", "RUSTUP_TOOLCHAIN",
                "ELAN_HOME", "LEAN", "QUINT", "CBMC", "VERIFAST", "Z3", "CLANG")
        return {k: os.environ[k] for k in keep if k in os.environ}

    def fresh(self):
        """Both trees once more, from Git, with nothing that was built."""
        tools = (self.tree / "build/tools").resolve()
        for tree in (self.tree, self.old):
            shutil.rmtree(tree)
        self.prepare()
        for link in (self.tree / "build/tools", self.old / "build/tools"):
            if tools.is_dir() and not link.exists():
                link.symlink_to(tools)

    def run(self, *command, tree=None):
        line = " ".join(shlex.quote(str(x)) for x in command)
        print(f"$ {line}", flush=True)
        done = subprocess.run([str(x) for x in command], cwd=tree or self.tree, env=self.environment())
        if done.returncode:
            how = f"exit code {done.returncode}" if done.returncode > 0 else f"a crash with signal {-done.returncode}"
            raise Refused(f"{how} from: {line}", None if done.returncode > 0 else
                          "the library wrote or read outside its memory. `make sanitize` or fuzz/README.md finds the line")

    def make(self, *targets, tree=None):
        self.run("make", "-s", "-j" + self.jobs, *targets, tree=tree)

    def build(self, *targets, tree=None):
        """Build the library or a program with it. A failure here says nothing about answers."""
        try:
            self.make(*targets, tree=tree)
        except Refused as e:
            raise Refused(e.what, "the code has to build without a warning in both builds, with GCC and Clang. See above") from None

    # ---- Stage 1 ----

    def files(self):
        """A submission changes the library, adds one log entry and perhaps proofs."""
        bad, logs, sources, proofs = [], [], [], []
        found = changes(self.root, self.base, self.head)
        for mode, path, status in found:
            if FREE.fullmatch(path):
                continue
            allowed = SOURCE.fullmatch(path) or status == "A" and (LOG.fullmatch(path) or PROOF.fullmatch(path))
            if not allowed:
                bad.append(f"{path}: this file belongs to the judge")
            elif status != "D" and mode != "100644":
                bad.append(f"{path}: not an ordinary file (mode {mode})")
            elif LOG.fullmatch(path):
                logs.append(path)
            elif status != "D":
                (sources if SOURCE.fullmatch(path) else proofs).append(path)
        if bad:
            raise Refused("\n".join(bad), "take these changes out. If the judge, a test or a definition is wrong, repair it in "
                          "its own pull request first, without a speed-up. New C files belong directly in src/")
        def text(path):
            return self.read(path).decode("utf-8", "replace")
        base = {path: data.decode("utf-8", "replace") for path, (_, data) in self.export(self.base).items()}
        now = {path: x for path, x in base.items() if path.startswith(("src/", "include/"))}
        for _, path, status in found:
            now.pop(path, None)
        now.update({path: text(path) for path in sources})
        bad = wording.problems(base, now, sources)
        for path in proofs:
            bad += wording.proof_problems(path, text(path))
        if bad:
            raise Refused("\n".join(bad), "the library may not know whether it is tested, measured or used, and a proof may not "
                          "run programs. If you need such a name for another reason, add it to research/wording.py in its own "
                          "pull request first")
        for path in logs:
            empty = [f for f in FIELDS if not re.search(rf"^{f}: *\S", text(path), re.M)]
            if empty:
                raise Refused(f"{path}: no text after {', '.join(empty)}", "fill it in as in research/log/README.md")
        if len(logs) != 1:
            raise Refused(f"{len(logs)} new entries in research/log/", "add exactly one, with your prediction. Copy the form in "
                          "research/log/README.md. Write 'Result: open' until you know")
        print(f"only src/, proofs and {logs[0]} differ from the base")
        return any(SOURCE.fullmatch(c.path) for c in found)

    # ---- Stage 2 ----

    def lean(self):
        self.make("check-formal-lean")
        files = sorted((self.tree / "research/proofs").glob("*.lean"))
        for file in files:
            self.proof(file)
        if files:
            # Lean ran what they say. Nothing that it could have reached is used again.
            self.fresh()

    def proof(self, file):
        """A contributor's own file: no gap, no new axiom. What the elaborator accepted is only
        a claim. A second process checks the compiled constants with the kernel."""
        built = self.work / "proofs"
        built.mkdir(exist_ok=True)
        lean = [os.environ.get("LEAN") or shutil.which("lean", path=f"{self.tree}/build/tools/bin:{os.environ['PATH']}")]
        env = ["env", f"LEAN_PATH={self.tree / 'build/formal-lean'}"]
        name = built / f"{file.stem}.olean"
        self.run(*env, *lean, "-DwarningAsError=true", "-o", name, file.relative_to(self.tree))
        self.run(*env, *lean, "--run", "research/replay.lean", name)

    def quint(self):
        self.make("check-quint")

    def apalache(self):
        self.make("verify-quint")

    def source(self):
        self.make(f"SOURCE_JOBS={min(3, int(self.jobs))}", "check-source")

    # ---- Stage 3 ----

    def builds(self, cc):
        """The flags of the two builds, as the public benchmark has them."""
        shown = subprocess.run(["make", "-pn", "-f", "Makefile", "none"], cwd=self.tree, capture_output=True, text=True,
                               env=self.environment()).stdout
        flags = {b: re.search(rf"^BENCH_C_{b} = (.*)$", shown, re.M)[1].replace("-flto=auto", "").strip()
                 for b in ("portable", "tuned")}
        # Clang needs another linker for link-time optimisation, and Valgrind does not know the
        # newest instructions of ARM. Neither side gets them.
        flags["tuned"] = flags["tuned"].replace("-mcpu=native", "").strip()
        other = "clang" in cc or platform.machine() in ("arm64", "aarch64")
        return flags, [f"BENCH_C_{b}={x}" for b, x in flags.items()] if other else []

    def oracle(self):
        self.make("build/oracle")
        for cc in self.compilers:
            flags, other = self.builds(cc)
            self.build("CC=" + cc, *other, "build/bench/portable/c", "build/bench/tuned/c")
            for build, options in flags.items():
                print(f"\n{cc}, {build} build", flush=True)
                self.build("CC=" + cc, "CFLAGS=" + options, "build/libcvm.so")
                self.run("env", "CC=" + cc, sys.executable, "-B", "formal/spec/compare.py", "--seed", self.seed)
                self.run(sys.executable, "-B", "research/probe.py", f"build/bench/{build}/c", self.seed)
                # What Starknet's own implementation said about trees with every syscall.
                self.build("CC=" + cc, *other, f"build/bench/{build}/play")
                self.run("env", f"PLAY=build/bench/{build}/play", sys.executable, "-B", "tests/play.py")

    # ---- Stage 4 ----

    def tests(self):
        for cc in self.compilers:
            for target in ("check", "check-heap", "check-stack"):
                self.make("CC=" + cc, target)
            # And with the flags of the build that is scored.
            self.make("CC=" + cc, "CFLAGS=" + self.builds(cc)[0]["tuned"], "check")

    def sanitize(self):
        for cc in self.compilers:
            self.make("CC=" + cc, "sanitize")
            tuned = self.builds(cc)[0]["tuned"].replace("-O3", "").strip()
            self.make("CC=" + cc, "SANBUILD=" + tuned, "sanitize")

    def fuzz(self):
        seed = str(int(self.seed, 16) % 2**31 + 1)
        for wide in ([], ["--wide"]):
            self.run(sys.executable, "-B", "fuzz/run.py", "--jobs", self.jobs, "--seconds", "90", "--seed", seed, *wide)

    # ---- Stages 5 and 6 ----

    def costs(self):
        """The cost module and, for each compiler, both trees, built."""
        for cc in self.compilers:
            _, other = self.builds(cc)
            what = ["CC=" + cc, "CFLAGS=-O3", *other, "all", "build/bench/portable/c", "build/bench/tuned/c",
                    "build/bench/parts/c", "build/bench/portable/play", "build/bench/tuned/play",
                    "build/bench/portable/rows", "build/bench/tuned/rows"]
            self.build(*what)
            try:
                self.build(*what, tree=self.old)
            except Refused:
                if not self.change:
                    raise
                print("The old sources do not build with the new interface. The change is compared with itself.")
                self.old = self.tree
            # The inputs are made with the library of the base, so no code of the submission
            # runs in this process.
            sys.path.insert(0, str(self.old / "research"))
            import costs
            print(flush=True)
            yield costs, costs.compiler(cc)

    def measured(self, costs):
        folder = self.work / "inputs"
        dear = costs.write(folder, self.seed)
        return costs.measure(self.tree, folder, dear), costs.measure(self.old, folder, dear)

    def refuse(self, bad):
        if bad:
            raise Refused("\n".join(what for what, _ in bad), "\n".join(dict.fromkeys(todo for _, todo in bad)))

    def budgets(self):
        for costs, name in self.costs():
            budgets = costs.load()
            today = budgets["today"].get(name, {})
            now, base = self.measured(costs)
            print(f"### Budgets, {name}\n\n{costs.table(now, base, today)}\n", flush=True)
            print(costs.grown(now, base), flush=True)
            self.store(name, now)
            if not today:
                print(f"No costs of the start are stored for {name}. The limits that need them did not run.")
            other = costs.other_answers(now, base)
            if self.change:
                self.report(other)
            self.refuse(costs.over(now, budgets["limits"], today, budgets["code_most"].get(name, {})) +
                        ([] if self.change else other + costs.dearer(now, base, budgets["limits"])))

    def store(self, name, now):
        """For `costs.py`, which makes the costs of a new start from these lines."""
        print("measured: " + json.dumps({name: {b: {k: v for k, v in x.items() if k not in ("answers", "functions")} for b, x in now.items()}}),
              flush=True)

    def report(self, other):
        """An ordinary change may give other receipts, if that is what it is for."""
        if other:
            print("Other receipts than the base, which is no fault if it is meant:\n" +
                  "\n".join("  " + what for what, _ in other), flush=True)

    def score(self):
        for costs, name in self.costs():
            budgets = costs.load()
            limits, today = budgets["limits"], budgets["today"].get(name)
            now, base = self.measured(costs)
            for found, tree in ((now, self.tree), (base, self.old)):
                for build, (extra, answers) in costs.rare(tree).items():
                    found[build]["cases"].update(extra)
                    found[build]["answers"].update(answers)
            self.store(name, now)
            folders = [self.work / "inputs"]
            for i in (1, 2):
                folders.append(self.work / f"inputs-{i}")
                costs.write(folders[-1], f"{self.seed}/{i}")
            print(f"### Score, {name}\n", flush=True)
            if today:
                print(f"**{100 * now['tuned']['mix'] / today['tuned']['mix']:.1f}** where the start is 100 and the goal is 50: "
                      f"{now['tuned']['mix']/1e6:.1f} million instructions for the mix, {today['tuned']['mix']/1e6:.1f} at the start.\n")
            print(costs.mix.table(folders[0], self.tree / "build/bench/parts")[0] + "\n", flush=True)
            print("| Instructions | " + " | ".join(f"{b} | change" for b in now) + " |\n| --- |" + " ---: | ---: |" * len(now))
            for case in ["mix", *(x for x in now["tuned"]["cases"] if not x.startswith(costs.RARE))]:
                pick = (lambda x: x["mix"]) if case == "mix" else (lambda x: x["cases"][case])
                print(f"| {case} | " + " | ".join(f"{pick(now[b]):,} | {pick(now[b])/pick(base[b])-1:+.1%}" for b in now) + " |")
            print("\n" + costs.rare_table(now, base), flush=True)
            bad = costs.other_answers(now, base)
            if self.change:
                self.report(bad)
            bad += costs.slower(now, base, budgets["today"].get(name, {}), limits)
            best = None
            print()
            for build in ("tuned", "portable") if name == SCORED else ():
                gains, same = costs.gains(self.tree, self.old, folders, build)
                if not same:
                    bad.append((f"{build}: the mix with new inputs gives other receipts than before", "a wrong answer has no cost"))
                ratio, low, high, noise = costs.times(self.tree, self.old, folders[0], build)
                print(f"{build}: {', '.join(f'{g:.2%}' for g in gains)} fewer instructions for the mix, with three sets of "
                      f"inputs. {ratio:.3f} times as fast, 95% interval {low:.3f} to {high:.3f}. The base differs from "
                      f"itself by {noise:.1%}.", flush=True)
                needed = max(limits["gain"], max(gains) - min(gains))
                if min(gains) > needed:
                    best = best or f"{min(gains):.2%} fewer instructions in the {build} build"
                if high < 2 - limits["case"] - noise:
                    bad.append((f"{build}: the mix takes longer, {ratio:.3f} times as fast",
                                "fewer instructions that take longer are no gain"))
            print()
            if self.change:
                print("This is not judged as a speed-up.")
                continue
            if name == SCORED and not best:
                bad.append((f"no gain: neither build needs over {limits['gain']:.1%} fewer instructions with each of three sets "
                            "of new inputs", "write down what you learned in the log and send only that. A failed attempt is "
                            "worth a pull request"))
            self.refuse(bad)
            print(f"ACCEPTED with {name}: " + (f"{best}, and nothing slower." if best else "nothing is slower. "
                                               f"Whether there is a gain is decided with {SCORED}."))


STAGES = [      # stage, step, the rule, what to do if it fails and the step has no better advice
    (1, "files", "Only src/ changes, with one log entry", ""),
    (2, "lean", "The proofs hold", "a theorem broke, or your proof has a gap. Lean names the line above"),
    (2, "quint", "Order, caches and delayed work do not show",
     "the path above gives another result than single steps without any cache. formal/Models.md explains both models"),
    (2, "apalache", "No short path breaks the models", "the models come from the base, so look at the tool first"),
    (2, "source", "The C code still fits its proofs",
     "formal/source/README.md says what each check reads. If the function changed on purpose, its proof has to follow in "
     "an earlier pull request"),
    (3, "oracle", "The library gives the answers of the definitions",
     "give the request above to build/oracle to see what is right. The seed repeats the run"),
    (4, "tests", "All tests pass, with no allocation in a call", "the failed test is named above"),
    (4, "sanitize", "No undefined behaviour and no access outside memory", "the report above names the line"),
    (4, "fuzz", "Hostile input is refused, and cairo-vm 4.0.0 agrees", "fuzz/README.md says how to repeat the input"),
    (5, "budgets", "Tables, memory, code size and the worst case stay within the limits", ""),
    (6, "score", "The mix is faster and nothing is slower", ""),
]


def default_base(root):
    try:
        return git(root, "merge-base", "HEAD", "origin/main").strip()
    except subprocess.CalledProcessError:
        sys.exit("no origin/main here. Fetch it, or name a commit: make judge BASE=...")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    names = [s[1] for s in STAGES]
    p.add_argument("--root", default=HERE.parent, help="the repository to judge")
    p.add_argument("--base", help="the commit to compare with")
    p.add_argument("--head", help="judge this commit, not the files in the folder")
    p.add_argument("--seed", help="hexadecimal. Repeats a run with the same inputs")
    p.add_argument("--only", help=f"some steps, with commas between: {', '.join(names)}")
    p.add_argument("--cc", default="gcc,clang", help="compilers, with commas between")
    p.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    p.add_argument("--work", help="folder for builds. Default: build/judge")
    p.add_argument("--change", action="store_true",
                   help="an ordinary change and no speed-up: take every file from it, and only report the score")
    p.add_argument("--from-base", action="store_true", help=argparse.SUPPRESS)
    args = p.parse_args()
    args.base = args.base or default_base(args.root)
    steps = args.only.split(",") if args.only else names
    if set(steps) - set(names):
        p.error(f"no step {', '.join(sorted(set(steps) - set(names)))}")
    judge = Judge(args)
    if steps != ["files"]:
        judge.prepare()
        if not args.from_base:
            # From here on the judge is the one of the base, not this copy.
            script = judge.tree / "research/judge.py"
            if not script.is_file():
                sys.exit(f"the base {judge.base[:9]} has no judge. Choose a later one with BASE=")
            os.execv(sys.executable, [sys.executable, "-B", str(script), *sys.argv[1:], "--root", str(judge.root),
                                      "--base", judge.base, "--seed", judge.seed, "--from-base"])
    print(f"judging {judge.root} against {judge.base[:9]}. Repeat with SEED={judge.seed}", flush=True)
    for stage, step, rule, todo in STAGES:
        if step not in steps:
            continue
        if args.change and step == "files":
            print("an ordinary change: any file may differ")
            continue
        print(f"\n== Stage {stage}, {step}: {rule}", flush=True)
        began = time.monotonic()
        try:
            if getattr(judge, step)() is False and steps == names:
                print("No code changed, so there is nothing more to judge. Send the log entry as it is.")
                return
        except Refused as e:
            print(f"\nREFUSED in stage {stage}, {step}\n  rule: {rule}\n  found: " + e.what.replace("\n", "\n         ") +
                  "\n  what to do: " + (e.todo or todo).replace("\n", "\n         ") +
                  f"\n  repeat: make judge BASE={judge.base[:9]} SEED={judge.seed} ONLY={step}", flush=True)
            sys.exit(1)
        except (subprocess.CalledProcessError, OSError) as e:
            sys.exit(f"\nBROKEN in stage {stage}, {step}: {e}\n{getattr(e, 'stderr', '') or ''}\n"
                     "The judge could not finish. This says nothing about the change.")
        print(f"passed in {time.monotonic() - began:.0f} s", flush=True)
    print("\nall stages passed" if len(steps) == len(names) else f"\npassed: {', '.join(steps)}")


if __name__ == "__main__":
    main()
