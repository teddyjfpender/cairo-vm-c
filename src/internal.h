#ifndef CVM_INTERNAL_H
#define CVM_INTERNAL_H

#include "cvm.h"
#include "builtin.h"
#include "aot.h"
#include "pedersen.h"
#include "hints.h"
#include "qm31.h"
#include "ec.h"
#include "blake_batch.h"
#if defined(CVM_BLAKE_WIDTH) && CVM_BLAKE_WIDTH >= 8
size_t cvm_blake_run(Cvm *v, size_t budget, const CvmAddr *stop,
                     const CvmHints *hints);
#endif
CvmError cvm_blake_step(Cvm *v, const CvmInsn *d, const CvmAddr a[3]);

int cvm_ecdsa_fast(const Felt *key, const Felt *msg, const Felt *r,
                   const Felt *s, const CvmCurveTable *table);

typedef struct {
    CvmValue *data;
    size_t cap, used;
    CvmBuiltin builtin;
    int arena_info;
    const CvmSignature *signatures;
    size_t signature_count;
} Segment;

typedef struct {
    CvmInsn insn;
    unsigned char valid, kind;
    /* APPEND and grouped INDIRECT store spans, jumps store targets, ADVANCE its constant.
     * cvm_prepare leaves a step PLAIN if it needs more than these four bytes. */
    unsigned argument;
} Plan;

enum { CVM_PLAIN, CVM_APPEND, CVM_CALL, CVM_RET, CVM_JUMP, CVM_BRANCH,
       CVM_ADVANCE, CVM_INDIRECT, CVM_EQUATION };

struct CvmProgram {
    size_t count;
    CvmValue *image;
    Plan *plan;
    unsigned char *plain_ops;
};

/* For the few small functions that the loop for classes runs in every step. A
 * compiler that finds two callers makes calls of them. The large ones stay APART:
 * inside the loop they would take the registers of the steps that need none of them. */
#ifdef __GNUC__
#define CVM_HOT __attribute__((always_inline)) __inline__
#define CVM_APART __attribute__((noinline))
/* Prepares or ends a whole run, happens at most a few times in one, or explains a failure.
 * Small code matters there, not speed. Never for what each call of a contract does: GCC
 * takes every path that leads to such a function for a rare one and makes it slow too. */
#define CVM_COLD __attribute__((cold,noinline))
#else
#define CVM_HOT
#define CVM_APART
#define CVM_COLD
#endif

/* Refinements of Plan.kind used only with this exact hint table. */
enum {
    OP_LEAF = CVM_EQUATION+1, OP_TEST,
    OP_AP, OP_FP, OP_CONSTANT, OP_BUMP, OP_SOLVE, OP_ARITH, OP_REPEAT,
    OP_RUN, OP_MOVE = 211, OP_PERIOD = 235, OP_CALC,
    /* All tags from OP_HINT upwards run the hint first. OP_FUSED is one comparison and its jump. */
    OP_HINT = 245, OP_WITNESS, OP_FUSED = 255
};

enum { CVM_RUN_MAX = 2 + (OP_MOVE-OP_RUN)/8,
       CVM_CALC_MAX = 2 + OP_HINT-OP_CALC };
/* All unhinted spans fit below OP_HINT. Witness spans fit below OP_FUSED. */
typedef char CvmTagLayout[(OP_RUN < OP_MOVE && OP_MOVE+CVM_RUN_MAX-3 < OP_PERIOD &&
                           OP_WITNESS+CVM_CALC_MAX-3 < OP_FUSED && OP_FUSED <= 255) ? 1 : -1];

/* Per-hint tags. Zero selects the generic path. Other rows use their
 * simple CvmHintKind, LE for LE_ADDR, or an exact immediate case here. */
enum { Q_LT128 = CVM_HINT_COUNT, Q_DIV64, Q_DIV128 };

/* Disjoint tagged spans share a scratch-free schedule. An arithmetic
 * span stores the shift for each immediate product at its own PC.
 * A mixed append span uses one record per instruction in execution
 * order, starting at the first PC. The high five bits of code count
 * literal words through this step. Low bits select the stack base,
 * a literal copy or an adjustment. delta is relative to the entry AP
 * or FP, biased by 128. Other entries are never read. */
typedef struct {
    unsigned char delta, code;
} CvmPrepared;
enum { PUSH_FP = 1, PUSH_LITERAL = 2, PUSH_ADJUST = 4 };
typedef char CvmPreparedLayout[sizeof(CvmPrepared) == 2 && CVM_RUN_MAX < 32 ? 1 : -1];

struct CvmHints {
    const CvmProgram *program;
    /* The hints of word i are the rows from bounds[i] to bounds[i+1].
     * This owns the allocation, including the end sentinel, the records
     * of prepared spans and the trailing per-word and per-hint tags. */
    unsigned *bounds;
    CvmHint *hints;
    unsigned char *ops;
    unsigned char *direct;
    CvmPrepared *prepared;
};

/* A longer table is refused, so an index always fits into its four bytes, and all classes
 * run through the same loop. formal/source/width.c puts a small number here. */
#ifndef CVM_HINTS_MOST
#define CVM_HINTS_MOST UINT_MAX
#endif

struct CvmModule {
    const Felt *image;
    size_t count;
    size_t (*dispatch)(Cvm *v, size_t remain, const CvmAddr *stop,
                       const CvmHints *hints);
};

/* What the Cairo 0 hint gave for a key and its message. good: they were checked. */
typedef struct {
    CvmSignature signature;
    int given, good;
} SignedPair;

typedef struct CvmDictScope CvmDictScope;
typedef struct { CvmAddr addr; size_t used; } CvmUndo;

/* One small, direct-mapped cache per active VM. Entries only hold
 * results of pure multi-output builtins from the current run. */
#define CVM_RESULTS 16
typedef struct {
    Felt input[8], output[8];
} InstanceResult;

/* Clear the contiguous tags on reset without touching the data pages. */
typedef struct {
    CvmBuiltin kind[CVM_RESULTS];
    InstanceResult slots[CVM_RESULTS];
} ResultMemo;

/* Keep the first 32 Pedersen instances across deduction and validation.
 * One validity bit per entry, scoped to this VM run. The index selects a
 * candidate only. Both full inputs must match, even across segments. */
#define CVM_PAIRS 32
typedef struct {
    Felt input[2], output;
} PairResult;
typedef struct {
    CvmWord valid;
    PairResult slots[CVM_PAIRS];
    PedersenPrefix prefix;
} PairMemo;

struct Cvm {
    CvmRegs r;
    const CvmProgram *program;
    Segment *segments;
    size_t count;
    unsigned extensions;
    int strict_v4;
    int assigned_only;
    const CvmPedersenTable *table;
    CvmCache *cache;
    const CvmCurveTable *curve;
    CvmBases *bases;
    const CvmModule *module;
    ResultMemo *results;
    PairMemo *pairs;
    /* Per-run Cairo 1 hint scope. Zero denotes absent in both fields. */
    int excluded_arc;
    CvmAddr constant_next;
    CvmDictScope *dict;
    CvmUndo *undo;
    size_t circuit_cap;
    const Felt *points;
    size_t point_count, point_index;
    struct CvmTemps *temps;
    size_t temp_count;
    /* Points on demand for RandomEcPoint, instead of the array above. */
    int (*draw)(void *context, Felt xy[2]);
    void *draw_context;
    /* A Cairo 0 call checks a signature when the second cell of its pair is
     * written, see cvm_signed. Otherwise cvm_validate checks them all. */
    int sign_at_write;
    SignedPair *pairs_signed;   /* of the only ECDSA segment, by instance */
    size_t signed_count;
    int hint_failed;            /* the last error came from a hint, not from its instruction */
    size_t blakes;              /* Blake2s instructions since the last reset */
    /* What was full at the last CVM_LIMIT: the segment, or one of the names
     * below. A pointer, because checks see a const machine. */
    long *full;
    /* Asked when a write lies behind the end of a segment: did that grow now?
     * NULL: never. Within what cvm_new reserved for the segment only, so once. */
    int (*grow)(void *context, long seg);
    void *grow_context;
    /* Non-NULL only in the private checked CPU of a CvmCompact.
     * Segment.data is then NULL and packed[i] holds its mutable cells. */
    Felt **packed;
};

enum { CVM_FULL_SEGMENTS = -1, CVM_FULL_KEYS = -2, CVM_FULL_ACCESSES = -3, CVM_FULL_GATES = -4,
       CVM_FULL_NOTHING = -5 };         /* no FULL yet: memory ran out */
/* cvm_new sets the pointer. The proofs in formal/ have machines without it. */
#define FULL(v,what) ((v)->full ? (void)(*(v)->full = (long)(what)) : (void)0, CVM_LIMIT)
#define FITS_WORD(f) (!((f).limb[1] | (f).limb[2] | (f).limb[3]))
/* For words of a program, whose top limb is nearly always zero. */
#define VALID_WORD(p) (!(p)->limb[3] || felt_valid(p))
#define SAME(a,b) ((a).seg == (b).seg && (a).off == (b).off)
#define TRY(action) do { CvmError err_ = (action); if (err_ != CVM_OK) return err_; } while (0)

int cvm_pack96(CvmWord out[6], const Felt w[4]);
int cvm_read96(const Cvm *vm, CvmAddr addr, CvmWord out[6], int *known);
int cvm_mod_eval(int mul, CvmWord x[6], const CvmWord p[6],
                 const CvmWord a[6], const CvmWord b[6]);
/* A machine can serve one program after another. cvm_clear forgets everything
 * that the last one left while that program still exists. cvm_shape then binds
 * the next one. Its segments must fit in what cvm_new reserved. */
void cvm_clear(Cvm *v, size_t first_plain, size_t plain_cells);
CvmError cvm_shape(Cvm *v, const CvmProgram *p, const size_t *caps);
/* cvm_run_hinted with the fast class loop and the registers before each step.
 * rows has room for budget entries, *done of them are valid. */
CvmError cvm_observe_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                            size_t budget, const CvmAddr *stop, CvmRegs *rows,
                            size_t *done);
void cvm_keccak_f(unsigned long lanes[25]);
Segment *cvm_temp_segment(const Cvm *v, long seg);
void cvm_temp_release(Cvm *v);
void cvm_temp_reset(Cvm *v);
void cvm_dict_release(Cvm *v);
void cvm_dict_clear(Cvm *v);
/* What the reservations of dict.h and circuit.h take. */
size_t cvm_dict_bytes(size_t keys, size_t accesses);
size_t cvm_circuit_bytes(size_t gates);
/* The dictionary hints. The squash ones share a cursor over the sorted accesses,
 * which cvm_dict_squash puts on the first. */
CvmError cvm_dict_new(Cvm *v, CvmHost *host, CvmAddr arena);
CvmError cvm_dict_index(Cvm *v, CvmAddr end, CvmAddr dst);
CvmError cvm_dict_read(Cvm *v, CvmAddr dict, const Felt *key, CvmAddr dst);
CvmError cvm_dict_write(Cvm *v, CvmAddr entry, const Felt *key, const CvmValue *value);
CvmError cvm_dict_update(Cvm *v, CvmAddr end, const CvmValue *value);
CvmError cvm_dict_squash(Cvm *v, CvmAddr base, const Felt *count, const CvmAddr dst[2]);
CvmError cvm_squash_access(Cvm *v, CvmAddr dst);
CvmError cvm_squash_more(Cvm *v, CvmAddr dst, int more);
CvmError cvm_squash_delta(Cvm *v, CvmAddr dst);
CvmError cvm_squash_next(Cvm *v, CvmAddr dst);
/* Only for rows checked by the CASM or Cairo 0 class compiler. */
void cvm_plain_ops(CvmProgram *p);
CvmHints *cvm_plan_hints(const CvmProgram *p, const CvmHint *rows, size_t n);
CvmError cvm_legacy_hint(Cvm *v, const CvmHint *h, CvmHost *host);
/* cvm_hint for a row that cvm_hints has checked. */
CvmError cvm_hint_run(Cvm *v, const CvmHint *h, CvmHost *host);
/* Class loop only. The host, PC and mutability are established. */
CvmError cvm_class_hint(Cvm *v, const CvmHint *h, CvmHost *host);
const char *cvm_hint_name(CvmHintKind kind);
/* NULL if code of this many words can have the hints, else what is wrong with
 * the first bad one. */
const char *cvm_hints_refused(const CvmHint *hints, size_t n, size_t words, size_t *index);
CvmError cvm_hint_arcs(Cvm *v, CvmAddr at0, const Felt *a, const Felt *b);
CvmError cvm_hint_commit(Cvm *v, const CvmAddr *at, const CvmValue *out, int n);
int cvm_cached_field_sqrt(CvmCache *cache, Felt *out, const Felt *in,
                          const CvmCurveTable *table);
int cvm_cached_poseidon(CvmCache *cache, Felt out[3], const Felt in[3]);
int cvm_hash_pair(const Cvm *v, Felt *out, const Felt in[2]);
CvmError cvm_validate_value(CvmBuiltin kind, const CvmValue *x);
CvmError cvm_signed(const Cvm *v, CvmAddr a, const CvmValue *x);
/* Cells of one instance. */
size_t cvm_builtin_width(CvmBuiltin kind);
/* The Cairo 1 loader owns the single synthetic return. Bare programs and
 * Cairo 0 classes keep the exact caller-supplied length. */
CvmProgram *cvm_class_program(const Felt *code, size_t words);
void cvm_prepare(CvmProgram *p);
int cvm_divrem_legacy(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                      const CvmWord *b, int width);
int cvm_divrem_n(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                 const CvmWord *b, int width);
void cvm_nat_mul(CvmWord *product, const CvmWord *a, const CvmWord *b, int words);
int cvm_divrem(CvmWord *q, CvmWord *r, const CvmWord *a, int n, const CvmWord *b);
void cvm_wide(Felt *lo, Felt *hi, const Felt *a, const Felt *b);
int cvm_equal(const CvmValue *x, const CvmValue *y);
CvmError cvm_check(const Cvm *v, CvmAddr a, const CvmValue *x);
/* Did the segment grow that was full at the last CVM_LIMIT? Then the write can be done
 * again. The writes themselves do not ask: every one of them would pay for it. execute
 * in call.c does so for instructions. A hint must not be done twice, so it asks where
 * it writes, but only if that can be behind an array that the call was given: not in
 * the stack, nor in a dictionary. */
int cvm_room(const Cvm *v);
#define TRY_ROOM(v,write) do { \
    CvmError e_; \
    do e_ = (write); while (e_ == CVM_LIMIT && cvm_room(v)); \
    if (e_) return e_; \
} while (0)
/* Like cvm_write, for a stable source outside VM segment storage. */
CvmError cvm_write_ref(Cvm *v, CvmAddr a, const CvmValue *x);
CvmError cvm_write_gate(Cvm *v, CvmAddr a, const CvmValue *x,
                        size_t *changes, size_t limit);
void cvm_repeat(CvmValue *dst, const CvmValue *src, size_t n);
void cvm_put(Cvm *v, CvmAddr a, const CvmValue *x);
CvmError cvm_operands_at(const Cvm *v, const CvmRegs *before,
                         const CvmInsn *d, CvmAddr out[3]);
CvmError cvm_execute(Cvm *v, const CvmInsn *d);
int cvm_open_instruction(const Cvm *v);
#endif
