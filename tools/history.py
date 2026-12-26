"""Bind a successful native runner execution to Lean's registered dispatcher."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from vm import Addr, ROOT, read, regs, size

sys.path.insert(0, str(ROOT / "tests"))
from lean_home import home


def encode(v, config, document, segments, trace, count, base, padding):
    """Export actual C rows and assignments before freeing the VM."""
    def state(r):
        s, i, ap, fp = r.row()
        return [[str(s), str(i)], str(ap), str(fp)]

    cells = []
    for seg in range(segments):
        for off in range(size(v, seg)):
            x = read(v, Addr(seg, off)).export()
            if x is not None:
                value = (["felt", x["felt"]] if "felt" in x else
                         ["ptr", list(map(str, x["ptr"]))])
                cells.append([[str(seg), str(off)], value])
    words = [str(int(w, 16)) for w in document["data"]]
    # The trace carries no alternative layout or builtin configuration.
    # q.startState in Lean rebuilds the actual plan from the outer object.
    rows = [state(trace[i]) for i in range(count)] + [state(regs(v))]
    history = ["cairo-vm-trace-v1", ["plain", [], [False]*3], [["0", "0"], words],
               rows, cells, [], [], ["executed"]]
    return dict(layout=config.layout.decode("ascii"), names=document["builtins"],
                proof=bool(config.proof), modular=bool(config.modular),
                allow=bool(config.allow_missing), entry=config.entry, finish=config.finish,
                fuel=count, words=words, history=history, base=base, padding=padding)


def files(directory, result):
    """Pass explicit paths, independent of embedded witness metadata."""
    trace = directory / "trace.bin"
    memory = directory / "memory.bin"
    trace.write_bytes(result["trace"])
    memory.write_bytes(result["memory"])
    if "public" not in result:
        return ["--plain", trace, memory]
    public = directory / "public.json"
    public.write_text(json.dumps(result["public"], sort_keys=True))
    return ["--proof", trace, memory, public]


def check(claim, result, lean_bin=None):
    """Check the exact C bytes against Lean before publishing any file."""
    command = [lean_bin] if lean_bin else ["lake", "env", "lean"]
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "history.jsonl"
        path.write_text(json.dumps(claim, separators=(",", ":")) + "\n")
        exports = files(Path(tmp), result)
        answer = subprocess.run([*command, "--run", ROOT/"tools/lean_runner.lean", path, *exports],
                                cwd=home(), stdout=subprocess.PIPE, text=True)
    if answer.returncode or answer.stdout.splitlines() != ["true"]:
        raise ValueError(f"Lean rejected runner history or checker failed: {answer.stdout[-600:]}")
