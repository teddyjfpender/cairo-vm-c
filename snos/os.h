#ifndef SNOS_OS_H
#define SNOS_OS_H

#include <stdint.h>
#include "cvm.h"
#include "curve.h"
#ifdef __cplusplus
extern "C" {
#endif

/* all_cairo, eleven builtins, untampered full output without KZG.
 * The caller pins the compiled program and the six expected output words
 * (old root, new root, predecessor height, last height, parent and tip hash).
 * The VM never uses those outputs as hint inputs. */
typedef struct SnosRun SnosRun;
typedef struct {
    const Felt *code;
    size_t words, main_pc;
    const size_t *capacity;
    size_t segments, max_steps;
    Felt expected[6];
    /* Optional shared, immutable inputs. If compiled is supplied, leave code
     * NULL and set words to its length. Both borrowed objects must outlive
     * the resulting run. The raw code and capacity arrays need not. */
    const CvmProgram *compiled;
    const CvmPedersenTable *table;
} SnosPlan;

typedef struct {
    size_t steps, holes, output_words, reserved_cells;
    CvmRegs registers;
} SnosStats;

/* Allocation-free admission check. Counts logical cell payload, the
 * access bitmap, optional step index and an upper bound on raw memory.bin.
 * Excludes allocator rounding, program plans, VM caches and host storage.
 * This checks the shape, not the code, hint semantics or output. */
typedef struct {
    size_t reserved_cells, cell_bytes, access_bytes, index_bytes, memory_bin_bound;
} SnosFootprint;
CvmError snos_preflight(const SnosPlan *plan, SnosFootprint *footprint);

/* Both callbacks are optional. Seed is called once after frame setup.
 * Step runs immediately before each instruction. Return a VM error on
 * any unsupported hint. No callback may retain the borrowed run. */
typedef CvmError (*SnosHint)(void *context, SnosRun *run, CvmRegs regs);
typedef struct {
    void *context;
    SnosHint seed, step;
} SnosHints;

/* Optional seed-time index. bounds[0..words] are monotone cumulative
 * hint counts beginning at zero, one interval per program word. A step
 * callback is required. It still runs for all out-of-image PCs and once
 * before every visit to a nonempty interval. The index is copied into
 * bounded execution spans. The caller can release bounds on return. */
CvmError snos_index_hints(SnosRun *run, const uint32_t *bounds, size_t words);

/* Trusted C hint providers may assign stack, builtin and auxiliary
 * cells. No direct program, frame, output, or return-segment writes.
 * On failure the partial run is destroyed. The result owns its VM and any
 * code and tables it builds. Keep borrowed compiled objects alive. */
CvmError snos_assign(SnosRun *run, CvmAddr address, CvmValue value);
CvmValue snos_read(const SnosRun *run, CvmAddr address);
CvmError snos_execute(const SnosPlan *plan, const SnosHints *hints,
                      SnosRun **result, SnosStats *stats);
void snos_free(SnosRun *run);

/* Direct streaming handoff. Member name and bytes are borrowed. Each member
 * is contiguous and ends with one zero-length callback. Discard the entire
 * stream on any error. The ZIP helper never overwrites a destination. */
typedef CvmError (*SnosSink)(void *, const char *member,
                             const unsigned char *data, size_t size);
CvmError snos_members(const SnosRun *run, SnosSink sink, void *context);
/* FAST is the default. COMPACT uses a bounded ISA-L level 1 workspace. */
typedef enum { SNOS_FAST, SNOS_COMPACT, SNOS_PARALLEL } SnosCompression;

/* Linux sealed descriptor, positioned at zero with FD_CLOEXEC. The caller
 * owns *fd and closes it after its consumer exits. No pathname is created.
 * Small inputs use STORE, larger ones use bounded parallel compression.
 * workers=0 selects the default. Explicit worker counts range from 1 to 6. */
CvmError snos_seal(const SnosRun *run, unsigned workers, int *fd);
/* Single-use variant for proving. With valid arguments, consumes *run
 * and sets it to NULL even on I/O failure. The encoder can release
 * complete private VM pages while building the archive. Optional released
 * reports bytes successfully advised away, not peak RSS savings. */
CvmError snos_seal_take(SnosRun **run, unsigned workers, int *fd, size_t *released);
/* Use a private directory on a filesystem supporting hard links and
 * directory fsync. On success file and directory are synchronized.
 * A late error can leave a complete destination. Verify before retry. */
CvmError snos_save_as(const SnosRun *run, const char *destination, SnosCompression mode);
CvmError snos_save(const SnosRun *run, const char *destination);

#ifdef __cplusplus
}
#endif
#endif
