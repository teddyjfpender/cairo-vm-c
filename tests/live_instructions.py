"""Synthetic checks. Pass --native to exercise the actual x86-64 probes."""
from copy import deepcopy
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "bench"))
import live_instructions as ic

SAMPLE = """
.text
.globl sample
.type sample,@function
sample: # compiler comment
.cfi_startproc
    movq %rdi, %rax
    testq %rdi, %rdi
.Lflags:
    je .Lzero
    incq %rax
.Lzero:
    retq
.cfi_endproc
.section .note.GNU-stack,"",@progbits
"""


def reject(f, *args):
    try:
        f(*args)
    except ValueError:
        return
    raise AssertionError("invalid input accepted")


def parser():
    names = []
    code = ic.instrument(SAMPLE, "test", names)
    ic.require(names == ["test.sample"] and
               re.findall(r"leaq (\d+)\(%rax\)", code) == ["2", "1", "1", "1"], "block split")
    reject(ic.instrument, SAMPLE, "test", names)
    for bad in (".byte 1", "nop; retq", "rep movsb", ".cfi_endproc"):
        reject(ic.instrument, SAMPLE.replace("incq %rax", bad), "test", [])
    reject(ic.instrument, SAMPLE.replace(".cfi_endproc", ""), "test", [])
    reject(ic.instrument, SAMPLE + "nop", "test", [])


def seal(row):
    row.pop("sha256", None)
    row["sha256"] = ic.checksum(row)
    return row


def fixture(tag, kind):
    counts = {"cpu.cvm_run_hinted": 7, "felt.product": 3, "store.cvm_read": 1, "test.idle": 0}
    modules = ic.by_module(counts)
    work = ic.TOTALS[kind]
    row = dict(profile=ic.SCHEMA, scope=ic.SCOPE, excludes=ic.EXCLUDES, workload=kind,
               flags=ic.FLAGS, cpu=0, compiler="clang version 19.1", target="x86_64",
               provenance="git archive", commit=tag*40, journal_sha256=ic.JOURNALS[kind],
               work=work, cache=dict(entries=512, hits=1, misses=1),
               intervals={k: work[k] for k in ("steps", "frames", "syscalls")},
               functions=counts, symbols_sha256=ic.checksum(sorted(counts)),
               modules=modules, translation_units=sorted(modules), estimated_instructions=11,
               library_sha256=tag*64)
    for key in ("meter", "routes", "source", "tool", "helper", "instrumented"):
        row[key + "_sha256"] = "c"*64
    if kind == "window":
        row["blocks"] = 100
    else:
        row.update(controls_sha256=ic.CONTROLS, transactions_sha256=ic.ENVELOPES)
    return seal(row)


def reports():
    rows = [fixture(t,k) for t in "ab" for k in ("window","signed")]
    ic.compare(rows)
    reject(ic.compare, rows[:-1])
    reject(ic.compare, rows[::-1])
    for key, bad in (("journal_sha256", ic.JOURNALS["signed"]), ("blocks", 99),
                     ("estimated_instructions", 10), ("library_sha256", "f"*64),
                     ("functions", {"cpu.cvm_run_hinted": 11}),
                     ("intervals", rows[1]["intervals"]), ("commit", "deadbeef")):
        altered = deepcopy(rows)
        altered[0][key] = bad
        seal(altered[0])
        reject(ic.compare, altered)
    rows[0]["cache"]["hits"] += 1
    reject(ic.compare, rows)


def native():
    # Four instructions when the branch is taken, five otherwise. Each of
    # two frames calls sample twice. Host and pre-run calls must not count.
    with TemporaryDirectory() as tmp:
        asm = Path(tmp) / "sample.s"
        exe = Path(tmp) / "smoke"
        asm.write_text(ic.instrument(SAMPLE, "test", []))
        subprocess.run([ic.CC, "-O3", "-Iinclude", "-Ibench", "-DIC_SIZE=1",
                        asm, "-x", "c", "-", "-o", exe], cwd=ROOT, text=True, check=True,
                       input=r'''
#include "live_instructions.c"
CvmWord sample(CvmWord x);
CvmError cvm_run_hinted(Cvm *v, const CvmHints *h, CvmHost *host, size_t budget,
                        const CvmAddr *stop, CvmRegs *trace, size_t *done, int fast)
{
    CvmAddr at = {0,0};
    if (sample(0) != 0) return CVM_ASSERT;
    if (budget > 1 && host->syscall(host->context,v,at)) return CVM_ASSERT;
    *done = 1;
    return sample(11) == 12 ? CVM_OK : CVM_ASSERT;
}
static CvmError child(void *ctx, Cvm *v, CvmAddr at)
{
    CvmHost host = {0,child,NULL};
    size_t n;
    if (ctx || sample(7) != 8 || ic_run(NULL,NULL,&host,1,NULL,NULL,&n,1))
        return CVM_ASSERT;
    return sample(0) == 0 ? CVM_OK : CVM_ASSERT;
}
int main(void)
{
    CvmHost host = {0,child,NULL};
    size_t n;
    CvmWord output[4];
    if (sample(1) != 2 || ic_run(NULL,NULL,&host,2,NULL,NULL,&n,1)) return 1;
    if (host.syscall != child || host.context || !ic_read(output,4)) return 2;
    return output[0]!=2 || output[1]!=2 || output[2]!=1 || output[3]!=18;
}
''')
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    parser()
    reports()
    if sys.argv[1:] == ["--native"]:
        native()
        print("Nested native counters and flag preservation passed")
    print("Assembly parsing and instruction report controls passed")
