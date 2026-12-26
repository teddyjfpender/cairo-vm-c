/* Linked only into the private single-thread diagnostic shared object.
 * The MOV/LEA probes preserve flags, registers, and the SysV red zone.
 * No thread or asynchronous signal handler may enter another instrumented
 * function while a probe has saved RAX. */
#include <limits.h>
#include <string.h>
#include "hints.h"

__attribute__((visibility("hidden"))) CvmWord ic_saved, ic_counts[IC_SIZE];
static CvmWord total[IC_SIZE], frames, steps, callbacks;
static int active, invalid;

static void resume(void)
{
    if (active) invalid = 1;
    memset(ic_counts, 0, sizeof ic_counts);
    active = 1;
}

static void pause_counts(void)
{
    size_t i;
    if (!active) invalid = 1;
    active = 0;
    for (i = 0; i < IC_SIZE; ++i) {
        if (ic_counts[i] > ULONG_MAX - total[i]) invalid = 1;
        total[i] += ic_counts[i];
    }
}

typedef struct {
    CvmSyscall syscall;
    void *context;
} Parent;

/* Flush before entering the host. A nested frame gets its own intervals,
 * including when it also makes callbacks. Discard any host-side activity
 * by clearing the scratch counters on each resume. */
static CvmError callback(void *context, Cvm *v, CvmAddr at)
{
    Parent *p;
    CvmError rc;
    p = context;
    pause_counts();
    ++callbacks;
    rc = p->syscall(p->context, v, at);
    resume();
    return rc;
}

CvmError ic_run(Cvm *v, const CvmHints *hints, CvmHost *host, size_t budget,
                const CvmAddr *stop, CvmRegs *trace, size_t *done, int fast)
{
    Parent p;
    CvmError rc;
    if (!host || !done || !host->syscall || !fast || trace)
        return CVM_OPERAND;
    p.syscall = host->syscall;
    p.context = host->context;
    host->syscall = callback;
    host->context = &p;
    resume();
    rc = cvm_run_hinted(v,hints,host,budget,stop,trace,done,fast);
    pause_counts();
    host->syscall = p.syscall;
    host->context = p.context;
    ++frames;
    if (rc != CVM_OK || *done > budget || *done > ULONG_MAX - steps)
        invalid = 1;
    else
        steps += *done;
    return rc;
}

int ic_read(CvmWord *out, size_t n)
{
    if (active || invalid || n != IC_SIZE + 3) return 0;
    out[0] = frames;
    out[1] = steps;
    out[2] = callbacks;
    memcpy(out+3, total, sizeof total);
    return 1;
}
