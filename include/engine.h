#ifndef CVM_ENGINE_H
#define CVM_ENGINE_H
/* Embedding ABI 1. LP64 with 32-bit int and ordinary 32-bit C enums.
 * Native integers. Felt limbs run least to most significant. All counts
 * are elements, never bytes. See docs/embedding.md for profile limits. */
#include "builtin.h"
#include "frame.h"

#define CVM_ABI_VERSION 1UL
#define CVM_ENTRY_BUILTINS 12
#define CVM_PRECHARGE 10000UL
#define CVM_ENGINE_TABLES 1UL
#define CVM_WORKER_TRACE 1UL
#define CVM_WORKER_CHECKED 2UL
#define CVM_PROFILE_LEAF 1UL
#define CVM_PROFILE_TEST_222 2UL
#define CVM_EXTERNAL 1UL
#define CVM_CONSTRUCTOR 2UL
#define CVM_L1_HANDLER 3UL

typedef struct CvmEngine CvmEngine;
typedef struct CvmClass CvmClass;
typedef struct CvmWorker CvmWorker;
typedef struct {
    Felt selector;
    CvmWord kind, pc, count;
    CvmBuiltin builtins[CVM_ENTRY_BUILTINS];
} CvmEntry;
typedef struct {
    size_t segments, stack, cells, calldata, steps, writes, events;
    size_t cache_pairs, dict_keys, dict_accesses, gates;
    CvmWord flags;
} CvmLimits;
typedef struct {
    Felt caller, contract;
    CvmWord gas; /* gross, before entry charge */
    size_t steps;
    const Felt *args;
    size_t count;
    const CvmSlot *state; /* strictly increasing by key */
    size_t slots;
    const Felt *points; /* interleaved x,y for RandomEcPoint */
    size_t pairs;
} CvmRequest;
typedef struct {
    size_t steps, syscalls;
    CvmWord gas_left;
    int panicked;
    CvmSpan result; /* return or panic words */
    const CvmSlot *writes;
    size_t written;
    const CvmEvent *events;
    size_t emitted;
} CvmReceipt;

/* Creation copies inputs. Handle lifetimes nest: engine > class > workers.
 * The first two are immutable and shareable. Never use a worker concurrently.
 * Destruction accepts NULL. Failed construction always clears a valid out. */
CvmWord cvm_abi_version(void);
CvmError cvm_engine_create(CvmWord version, CvmWord flags, CvmEngine **out);
void cvm_engine_destroy(CvmEngine *engine);
/* Supply the unmodified CASM words. The engine adds the final RET. */
CvmError cvm_class_compile(const CvmEngine *engine, const Felt *code, size_t words,
                           const CvmHint *hints, size_t hint_count,
                           const CvmEntry *entries, size_t count, CvmClass **out);
void cvm_class_destroy(CvmClass *image);
CvmError cvm_worker_create(const CvmClass *image, CvmWord kind, const Felt *selector,
                           CvmWord profile, const CvmLimits *limits, CvmWorker **out);
void cvm_worker_destroy(CvmWorker *worker);
/* Also clears cross-call memoization. Does not securely erase memory. */
void cvm_worker_reset(CvmWorker *worker);
/* Borrows request arrays only during this call. Each call starts fresh.
 * CVM_OK requires checking receipt.panicked. Other errors expose no return
 * or effects. The step count records the executed prefix. Never commits. */
CvmError cvm_execute_call(CvmWorker *worker, const CvmRequest *request,
                          CvmReceipt *receipt);
/* Borrowed until next execute/reset/destroy. A trace is optional. Memory
 * includes provisional cells on a panic or a VM failure. The sink runs
 * synchronously and must not change, destroy or reenter the worker. */
typedef struct {
    const Cvm *memory;
    const CvmRegs *trace;
    size_t rows, segments, steps;
    CvmRegs final_regs;
    CvmError error;
    int panicked;
} CvmWitness;
typedef CvmError (*CvmSink)(void *context, const CvmWitness *witness);
CvmError cvm_witness_export(const CvmWorker *worker, CvmSink sink, void *context);
CvmError cvm_result_word(const CvmWorker *worker, size_t index, Felt *out);
#endif
