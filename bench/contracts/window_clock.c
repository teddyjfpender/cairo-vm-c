/* Optional diagnostic with the same native clock boundaries as the Rust
 * live peer. The original Python timer remains the primary comparison.
 * A nested call has its own VM, host, clock and accumulated CPU time. */
#define _POSIX_C_SOURCE 200809L
#include <limits.h>
#include <time.h>
#include "hints.h"

typedef struct {
    CvmSyscall syscall;
    void *context;
    CvmWord excluded;
    int failed;
} FrameClock;

#ifndef CVM_CLOCK_TEST
static int stamp(CvmWord *out)
{
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) || t.tv_sec < 0 ||
        (CvmWord)t.tv_sec > (ULONG_MAX-999999999UL)/1000000000UL) return 0;
    *out = (CvmWord)t.tv_sec * 1000000000UL + (CvmWord)t.tv_nsec;
    return 1;
}
#endif

static CvmError callback(void *context, Cvm *v, CvmAddr system)
{
    FrameClock *f;
    CvmWord before, after;
    CvmError rc;
    f = context;
    if (!stamp(&before)) {
        f->failed = 1;
        return CVM_LIMIT;
    }
    rc = f->syscall(f->context, v, system);
    if (!stamp(&after) || after < before || after-before > ULONG_MAX-f->excluded) {
        f->failed = 1;
        return CVM_LIMIT;
    }
    f->excluded += after-before;
    return rc;
}

CvmError window_time(Cvm *v, const CvmHints *hints, CvmHost *host,
                     size_t budget, const CvmAddr *stop, size_t *done, CvmWord *ns)
{
    FrameClock f;
    CvmWord begin, end;
    CvmError rc;
    *ns = 0;
    *done = 0;
    f.syscall = host->syscall;
    f.context = host->context;
    f.excluded = 0;
    f.failed = 0;
    if (f.syscall) {
        host->syscall = callback;
        host->context = &f;
    }
    if (!stamp(&begin)) rc = CVM_LIMIT;
    else {
        rc = cvm_run_hinted(v,hints,host,budget,stop,NULL,done,1);
        if (!stamp(&end) || f.failed || end < begin || end-begin < f.excluded)
            rc = CVM_LIMIT;
        else *ns = end-begin-f.excluded;
    }
    host->syscall = f.syscall;
    host->context = f.context;
    return rc;
}
