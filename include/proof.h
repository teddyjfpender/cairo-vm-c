#ifndef CVM_PROOF_H
#define CVM_PROOF_H
#include "runner.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Canonical CairoZero proof runs without hints. A trace has one row for each
 * instruction: the registers before it runs. Nothing here makes a STARK proof.
 *
 * cvm_proof_run is the padded path, for the layouts plain and small.
 * cvm_proof_unpadded is the path of STWO. It is a new function with a new
 * struct: cvm_proof_run and CvmProof are as they were, in source and in
 * memory, so their callers need no change. */
typedef struct {
    size_t steps, padding, holes, return_base;
    unsigned rc_min, rc_max;
    size_t sizes[6];
} CvmProof;

/* Restricted to plain, or small with at most the output builtin declared.
 * Reset, run to __end__, execute its mandatory self-jump and pad to a
 * power of two satisfying layout bounds. steps includes padding.
 * trace has limit entries. seen is caller-owned scratch of at least
 * stack extent + output extent bytes. Only consume outputs on success.
 * Use sizes for relocation. */
CvmError cvm_proof_run(Cvm *v, const CvmConfig *cfg, size_t limit,
                       CvmRegs *trace, unsigned char *seen, size_t bytes,
                       CvmProof *out, int fast);

/* The program, the stack, all builtins of a layout and the zeros of the
 * modulo builtins. */
#define CVM_PROOF_SEGMENTS (CVM_DECLARATIONS+3)
typedef struct {
    size_t steps;               /* rows, the end step included. 0: no run */
    size_t segments;            /* how many sizes there are */
    size_t start;               /* public cells at the start of the stack */
    size_t return_base, return_end; /* those that main returned */
    size_t output;              /* cells of the output segment, number 2 */
    /* What cairo-vm reserves for each segment: 2^k instances of a used
     * builtin, at least 16. cvm_size has what is really there. */
    size_t sizes[CVM_PROOF_SEGMENTS];
} CvmUnpadded;

/* Run to __end__ and once through its self-jump, with no row more. Then write
 * the builtin outputs that no instruction asked for.
 *
 * cfg      proof and modular are set, allow_missing is not. The layout is
 *          all_cairo_stwo or stwo_no_ecop.
 * v        Made by cvm_new with the number of segments that cvm_prepare_runner
 *          gives for cfg. A builtin segment needs room for whole instances.
 *          Pass CVM_BLAKE | CVM_BLAKE_FINAL | CVM_QM31 to cvm_new if the
 *          program may use these instructions. Others are refused as in
 *          cvm_require_v4, whatever v was told before.
 * limit    The entries of trace. A run needs one for each step. It has to be
 *          known before: a run that does not fit fails with CVM_LIMIT.
 * fast     0 selects the slower reference path, with the same results.
 *
 * All memory is the caller's. Nothing is allocated, and no pointer is kept.
 * Afterwards v holds the memory of the run, until its next run or cvm_reset.
 * The same v, trace and out can be used again: each run starts from nothing.
 *
 * On an error *out is all zero. Then cvm_proof_public refuses it, and so does
 * cvm_ranges with its sizes. v and trace are left as far as the run came, to
 * look for the reason. They are no witness.
 *
 * CVM_OPERAND      a NULL, no proof, allow_missing, or cvm_assigned_only
 * CVM_BUILTIN      another layout, no modular, a builtin that the layout lacks,
 *                  a false builtin value or a wrong stop pointer
 * CVM_ADDRESS      v has another number of segments, or a label is outside
 * CVM_INSTRUCTION  no jmp rel 0 at __end__, or an instruction Cairo lacks
 * CVM_EXTENSION    BLAKE2s or QM31, but v was made without them
 * CVM_LIMIT        limit rows or the room in v do not suffice
 * CVM_MISSING      an instance lacks an input, or a cell that was read is empty
 * and what else the instructions give, see cvm_error. */
CvmError cvm_proof_unpadded(Cvm *v, const CvmConfig *cfg, size_t limit,
                            CvmRegs *trace, CvmUnpadded *out, int fast);

/* The public cells, in the order of cairo-vm: the program, the start of the
 * stack, what main returned, the output. *count is their number, also if room
 * is too small: that is CVM_LIMIT, and no cell is written. Pass NULL and 0 to
 * ask for the number. An output that the program skipped is in the list, and
 * cvm_read finds it empty. */
CvmError cvm_proof_public(const CvmUnpadded *run, CvmAddr *cells, size_t room,
                          size_t *count);

#ifdef __cplusplus
}
#endif
#endif
