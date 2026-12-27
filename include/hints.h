#ifndef CVM_HINTS_H
#define CVM_HINTS_H
#include "cvm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { int fp, offset; } CvmRef;
typedef enum {
    CVM_IMM, CVM_DEREF, CVM_DOUBLE, CVM_ADD_IMM, CVM_MUL_IMM,
    CVM_ADD_REF, CVM_MUL_REF
} CvmExprKind;
typedef struct {
    CvmExprKind kind;
    CvmRef a, b;
    Felt imm;
} CvmExpr;

/* One number for each row of hint.def, so CVM_ALLOC is 0. Handing over a
 * refused kind is no mistake: cvm_class_compile answers with its reason. */
#define CVM_ROW(number, kind, name, inputs, outputs) , kind = number
#define CVM_REFUSE(number, kind, name, reason) , kind = number
#define CVM_RESERVE(number)
typedef enum {
    CVM_NO_HINT = 9             /* the number of no hint, always refused */
#include "hint.def"
} CvmHintKind;

/* 1 + the highest number that the library runs. */
#define CVM_ROW(number, kind, name, inputs, outputs) + 1
#define CVM_REFUSE(number, kind, name, reason)
#define CVM_RESERVE(number) + 1
enum { CVM_HINT_COUNT = 0
#include "hint.def"
};

#define CVM_HINT_OPERANDS 6
typedef struct {
    size_t pc;
    CvmHintKind kind;
    CvmExpr args[CVM_HINT_OPERANDS];
    CvmRef out[CVM_HINT_OPERANDS];
} CvmHint;

/* What a loader of CASM files needs to know about a hint. */
typedef struct {
    const char *name;           /* as in the file */
    const char *inputs;         /* the names of args and of out, in order and */
    const char *outputs;        /*   with a space between two */
    CvmHintKind kind;
    const char *refused;        /* NULL, or why no class with it can load */
} CvmHintInfo;

/* Row i of the table, or NULL behind the last. Two rows can share a name. Take
 * the first whose arguments are those of the file, or that is refused. */
const CvmHintInfo *cvm_hint_info(size_t i);
/* NULL if this library can run the hint, else what is wrong with it: a refused
 * or unknown kind, or an operand that no compiler writes. */
const char *cvm_hint_refused(const CvmHint *hint);

/* Dictionary hints need cvm_dict_reserve and EvalCircuit needs
 * cvm_circuit_reserve. The arc and squash hints and AllocConstantSize keep
 * state in the VM, cleared by cvm_reset. A fresh segment advances
 * next_segment. */
typedef struct CvmHints CvmHints;
/* Callbacks may read and write memory, but must preserve the calling
 * VM's registers and configuration. Nested calls use a separate VM. */
typedef CvmError (*CvmSyscall)(void *context, Cvm *v, CvmAddr system);
typedef struct {
    size_t next_segment;
    CvmSyscall syscall;
    void *context;
} CvmHost;

/* Supply an immutable, borrowed array of count public (x,y) pairs for
 * RandomEcPoint witnesses. Both coordinates are checked on the Stark
 * curve. cvm_reset rewinds consumption. Pass NULL,0 to detach the array.
 * This API supplies witnesses only and generates no randomness. */
CvmError cvm_hint_points(Cvm *v, const Felt *xy, size_t count);

/* Build once per class, free after the last execution. The index is
 * bound to the immutable program object and cannot outlive it. NULL if a
 * hint is refused, lies outside the program or is not in order of pc. */
CvmHints *cvm_hints(const CvmProgram *program, const CvmHint *hints, size_t n);
void cvm_hints_free(CvmHints *h);
CvmError cvm_hint(Cvm *v, const CvmHint *hint, CvmHost *host);
/* Hints commit individually before CPU fetch. They are untrusted witness
 * producers. A host must discard the frame on failure and roll back its
 * external journal. No hint executes for a stop PC or exhausted budget.
 * A callback may inspect *done and change a caller-owned stop for the
 * next fetch. It must not write to the output buffers (trace or done). */
CvmError cvm_run_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                        size_t budget, const CvmAddr *stop, CvmRegs *trace,
                        size_t *done, int fast);
#ifdef __cplusplus
}
#endif
#endif
