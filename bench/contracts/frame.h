#ifndef CVM_FRAME_H
#define CVM_FRAME_H
#include "hints.h"

/* A driver for the archived measurements of this folder and tests/frame.c, not
 * part of the library: use engine.h to run a contract. It runs one Cairo 1 entry
 * point with a bounded, discardable syscall journal.
 * The caller supplies immutable, sorted, distinct storage for one contract.
 * Missing keys fail. The archives were recorded without block and transaction,
 * so in ExecutionInfo those two pointers lead to empty segments: only for the
 * archived classes, which read no more than caller, contract and selector. */
typedef struct { Felt key, value; } CvmSlot;
typedef struct { CvmAddr begin, end; } CvmSpan;
typedef struct { CvmSpan keys, data; } CvmEvent;
typedef struct { CvmAddr at; CvmValue value; } CvmSeed;
typedef struct {
    const CvmSlot *state;
    size_t state_count;
    CvmSlot *writes;
    size_t write_capacity, write_count;
    CvmEvent *events;
    size_t event_capacity, event_count;
    Felt caller, contract, selector;
    CvmWord info_cost, read_cost, write_cost, emit_cost;
    CvmAddr system, stop;
    size_t next_segment, builtin_count;
    CvmRegs initial;
    const CvmSeed *seeds;
    size_t seed_count;
    /* Outputs valid only on success. Spans refer to this VM until reset. */
    CvmWord gas_left;
    CvmSpan result;
    size_t calls;
} CvmFrame;

/* Reset and initialize from seeds, run to stop, check return structure,
 * validate builtin stops, then expose effects. Caller owns all buffers.
 * For n builtins use segments 2..n+1, then costs, system, calldata,
 * saved FP and stop. The program trailer points to the costs. Supply
 * only that trailer, the costs, calldata and the n+6 initial stack cells
 * (builtin bases, gas, system, calldata span, saved FP and stop). All
 * bases have offset zero. AP and FP start at n+6. next_segment is n+7.
 * On failure write_count, event_count, calls and gas_left are zero. */
CvmError cvm_frame(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                   CvmRegs *trace, size_t *done, int fast);
#endif
