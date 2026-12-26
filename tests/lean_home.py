"""Where the Lean model of the VM lives.

The checks that run Lean need a checkout of cairo-vm-lean with its pinned
dependencies. CAIRO_VM_LEAN names it. The default is a sibling directory.
"""
import os
from pathlib import Path

LEAN = Path(os.environ.get("CAIRO_VM_LEAN") or
            Path(__file__).resolve().parents[2] / "cairo-vm-lean").resolve()
VECTORS = Path(__file__).resolve().parent / "vectors"


def home():
    if not (LEAN / "CairoVM/Execution/Dispatch.lean").is_file():
        raise SystemExit(f"no cairo-vm-lean checkout at {LEAN}: set CAIRO_VM_LEAN")
    return LEAN
