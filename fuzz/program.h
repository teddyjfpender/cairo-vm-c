#ifndef FUZZ_PROGRAM_H
#define FUZZ_PROGRAM_H
#include "builtin.h"
#include "hints.h"
#include "input.h"

/* A generated contract call. Any bytes give one. The builder runs each
 * instruction in the checked VM as soon as it is chosen, so it always knows
 * the registers and memory and can pick operands that exist and fit. */
#define CODE 1024
#define HINTS 96
#define CALLDATA 680
#define MAX_STEPS 400
#define SEGMENTS 40

typedef struct {
    Felt code[CODE];
    size_t words;
    CvmHint hints[HINTS]; /* increasing pc */
    size_t hint_count;
    size_t pc;
    CvmBuiltin builtins[10]; /* of the entry point, in frame order */
    size_t builtin_count;
    Felt calldata[CALLDATA];
    size_t cells;
    Felt points[4]; /* the answers to CVM_POINT */
    Felt keys[3], values[3]; /* storage before the call */
    size_t stack, cells_each; /* capacities, of one other segment */
    size_t dict_keys, dict_accesses, gates;
    CvmWord gas;
    int small_cache, test_prices;
    size_t steps; /* completed while building */
    CvmError end; /* what stopped the builder, or CVM_OK */
} Program;

typedef struct { CvmAddr at; CvmValue value; } Seed;

extern const Felt program_points[4]; /* two points on the curve */
/* The host of programs without syscalls. */
CvmError program_echo(void *context, Cvm *v, CvmAddr system);

/* With syscalls the program may ask the frame of the library for storage,
 * events and execution info. Without them it needs only program_echo. */
void program_build(Program *p, Input *in, int syscalls);
/* The same frame that cvm_execute_call sets up, for a plain VM. */
Cvm *program_vm(const Program *p, const CvmProgram *image);
/* The cells that are set before the first step. Returns their number. */
#define SEEDS (CALLDATA+32)
size_t program_seeds(const Program *p, Seed *out, CvmRegs *start, CvmAddr *stop);
void program_start(const Program *p, Cvm *v);
/* For the statistics: one program ran this far and ended so. */
void program_count(size_t steps, CvmError end);
/* The same for hints that ran. */
void program_hints(const CvmHint *hints, size_t n);
size_t program_next_segment(const Program *p);
#endif
