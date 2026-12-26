/* Optional Callgrind instrumentation. Keep Python and setup outside both
 * intervals. Dynamic dispatch through libffi obscures function entry
 * tracking on some systems, so use explicit requests at the C boundary. */
#include <valgrind/callgrind.h>
#include "frame.h"

CvmError measure_run(Cvm *v, size_t budget, const CvmAddr *stop,
                     CvmRegs *trace, size_t *done, int fast)
{
    CvmError result;
    CALLGRIND_START_INSTRUMENTATION;
    result = cvm_run(v,budget,stop,trace,done,fast);
    CALLGRIND_STOP_INSTRUMENTATION;
    return result;
}

CvmError measure_frame(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                       CvmRegs *trace, size_t *done, int fast)
{
    CvmError result;
    CALLGRIND_START_INSTRUMENTATION;
    result = cvm_frame(v,f,h,budget,trace,done,fast);
    CALLGRIND_STOP_INSTRUMENTATION;
    return result;
}
