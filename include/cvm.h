#ifndef CVM_H
#define CVM_H

#include <stddef.h>
#include "felt.h"
#include "decode.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long CvmWord;
typedef struct { long seg; CvmWord off; } CvmAddr;
typedef struct { CvmAddr pc; CvmWord ap, fp; } CvmRegs;

enum { CVM_EMPTY, CVM_FELT, CVM_PTR };
typedef struct {
    int kind;
    union { Felt f; CvmAddr p; } as;
} CvmValue;

typedef enum {
    CVM_OK, CVM_INSTRUCTION, CVM_OPERAND, CVM_ADDRESS,
    CVM_MISSING, CVM_CONFLICT, CVM_ASSERT, CVM_MATH,
    CVM_EXTENSION, CVM_LIMIT, CVM_BUILTIN, CVM_HINT, CVM_IDENTITY
} CvmError;

enum { CVM_BLAKE = 1, CVM_BLAKE_FINAL = 2, CVM_QM31 = 4 };
typedef struct CvmProgram CvmProgram;
typedef struct Cvm Cvm;

/* Compiled words are immutable and may be shared. The program must
 * outlive every VM constructed with it. All APIs use host64 coordinates. */
CvmProgram *cvm_program(const Felt *code, size_t words);
void cvm_program_free(CvmProgram *program);
/* caps[0] must include the program. Other capacities include initial data.
 * Reservations never grow during execution. Each VM owns its memory. */
Cvm *cvm_new(const CvmProgram *program, const size_t *caps,
             size_t segments, unsigned extensions);
void cvm_free(Cvm *vm);
/* Clear registers and memory. Keep program, flags, tables and builtin
 * layout. Drop signature bindings. No allocations or capacity changes. */
void cvm_reset(Cvm *vm);
CvmRegs cvm_regs(const Cvm *vm);
void cvm_start(Cvm *vm, CvmRegs regs);
void cvm_require_v4(Cvm *vm, int enabled);
/* Reject an instruction that would need to fill any hole. */
void cvm_assigned_only(Cvm *vm, int enabled);
size_t cvm_size(const Cvm *vm, long segment);
CvmValue cvm_read(const Cvm *vm, CvmAddr a);
CvmError cvm_write(Cvm *vm, CvmAddr a, CvmValue value);
CvmError cvm_step(Cvm *vm);
/* Finite prefix. On rejection the failing instruction has no effects.
 * trace, if supplied, has room for budget pre-step register rows. Only the
 * first *done of them have a meaning after the run.
 * done counts successful steps. A non-null stop is tested BEFORE fetch. */
CvmError cvm_run(Cvm *vm, size_t budget, const CvmAddr *stop,
                 CvmRegs *trace, size_t *done, int fast);
const char *cvm_error(CvmError code);
#ifdef __cplusplus
}
#endif
#endif
