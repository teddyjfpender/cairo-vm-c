#ifndef CVM_HINTS_H
#define CVM_HINTS_H
#include "cvm.h"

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

typedef enum {
    CVM_ALLOC, CVM_LT, CVM_LE, CVM_SPLIT, CVM_DIVMOD, CVM_WIDE,
    CVM_DIV256, CVM_DIV512, CVM_SYSCALL, CVM_UNKNOWN,
    CVM_SQRT, CVM_SQRT256, CVM_LE_ADDR, CVM_FIELD_SQRT,
    CVM_ARCS, CVM_ARC_FIRST, CVM_ARC_SECOND, CVM_ALLOC_CONST,
    CVM_DICT_ALLOC, CVM_DICT_INIT, CVM_DICT_UPDATE, CVM_DICT_INDEX,
    CVM_DICT_SQUASH, CVM_DICT_ACCESS, CVM_DICT_SKIP, CVM_DICT_DELTA,
    CVM_DICT_CONTINUE, CVM_DICT_NEXT,
    CVM_U256_INV, CVM_CIRCUIT, CVM_POINT, CVM_HINT_COUNT
} CvmHintKind;

typedef struct {
    size_t pc;
    CvmHintKind kind;
    CvmExpr args[6];
    CvmRef out[6];
} CvmHint;

/* In order: AllocSegment(dst), LT/LE(lhs,rhs => dst),
 * LinearSplit(value,scalar,max_x => x,y), DivMod(lhs,rhs => q,r),
 * WideMul128(lhs,rhs => low,high), Uint{256,512}DivMod(dividend limbs,
 * divisor limbs => quotient limbs, remainder limbs), SystemCall(ptr).
 * SquareRoot(value => dst), Uint256SquareRoot(value_low,value_high =>
 * sqrt0,sqrt1,remainder_low,remainder_high,sqrt_mul_2_minus_remainder_ge_u128),
 * LE_ADDR(lhs,rhs => dst), FieldSqrt(val => sqrt),
 * ARCS(range_check_ptr,a,b), ARC_FIRST and ARC_SECOND (=> skip),
 * AllocConstantSize(size => dst). The last four use per-VM scope,
 * cleared by cvm_reset. Each fresh segment advances next_segment.
 * Dictionary hints need cvm_dict_reserve. Their operand order follows
 * tools/casm.py and cairo-lang-casm 2.19.0. InitSquashData takes
 * (dict_accesses, ptr_diff, n_accesses => big_keys, first_key).
 * Integer limbs are base 2^128 and least significant first, except
 * sqrt0 and sqrt1 which are base 2^64. LE and LE_ADDR accept pointers. */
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
 * bound to the immutable program object and cannot outlive it. */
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
#endif
