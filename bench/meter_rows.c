/* Diagnostic build only. Count the successful steps accounted for inside
 * the interpreter and those passed to the register-row scanner. Link the
 * GNU wrappers as described in bench/meter_rows.md.
 * Neither wrapper changes the call, its result or any of its arguments. */
#include <stdio.h>
#include "touch.h"

static size_t direct, deferred;

#ifndef METER_BASELINE
CvmError __real_cvm_meter_hinted(Cvm *, const CvmHints *, CvmHost *, size_t,
                                 const CvmAddr *, CvmRegs *, size_t *, CvmTouch *, size_t *);
CvmError __wrap_cvm_meter_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                                 size_t budget, const CvmAddr *stop, CvmRegs *rows,
                                 size_t *done, CvmTouch *touch, size_t *skipped)
{
    CvmError err = __real_cvm_meter_hinted(v,h,host,budget,stop,rows,done,touch,skipped);
    __atomic_fetch_add(&direct,*skipped,__ATOMIC_RELAXED);
    return err;
}

#endif

CvmError __real_cvm_touch_rows(const Cvm *, CvmTouch *, const CvmRegs *, size_t);
CvmError __wrap_cvm_touch_rows(const Cvm *v, CvmTouch *touch, const CvmRegs *rows, size_t n)
{
    __atomic_fetch_add(&deferred,n,__ATOMIC_RELAXED);
    return __real_cvm_touch_rows(v,touch,rows,n);
}

__attribute__((destructor)) static void counts(void)
{
    fprintf(stderr,"direct %lu deferred %lu\n",(unsigned long)direct,(unsigned long)deferred);
}
