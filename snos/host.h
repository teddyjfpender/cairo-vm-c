#ifndef SNOS_HOST_H
#define SNOS_HOST_H

#ifdef __cplusplus
extern "C" {
#endif

#include "parallel.h"

/* The caller pins block metadata, the parent reader and class registry, and
 * supplies the expected receipt identities independently of this execution. */
typedef struct {
    Felt hash, fee;
    BfStatus status; /* BF_INCLUDED or BF_REVERTED */
} SnosExpected;

typedef struct {
    const char *version; /* 0.14.4, or 0.14.3 only when count is zero */
    const BfBlock *block;
    const Felt *old_hash;
    const BfBouncerConfig *config;
    BfRead read;
    BfResolve resolve;
    void *context;
    const BfInput *inputs;
    const SnosExpected *expected;
    size_t count, workers;
    int keep_raw_reads;
    int keep_witness; /* opt in to call inputs and ordered VM accesses */
} SnosHostRequest;

typedef struct {
    BfReceipt receipt;
    const BfFailure *failure; /* optional, only on a paid revert */
} SnosExecution;

typedef struct {
    BfSpace space;
    Felt address, key, value;
} SnosRead;

typedef struct {
    BfSpace space;
    Felt address, key, before, after;
    Felt compressed_address, compressed_key;
} SnosWrite;

typedef struct {
    BfSummary summary;
    const SnosExecution *transactions;
    const SnosRead *raw_reads, *os_reads;
    const SnosWrite *writes;
    size_t count, nraw, nos, nwrites, bytes;
    /* One entry per committed transaction with keep_witness, otherwise
     * NULL. Calls refer to the corresponding transaction's receipt. */
    const BfWitness *witnesses;
} SnosCapture;

typedef enum {
    SNOS_HOST_OK, SNOS_HOST_INPUT, SNOS_HOST_VERSION, SNOS_HOST_SPACE,
    SNOS_HOST_RECEIPT, SNOS_HOST_EXECUTION, SNOS_HOST_INVARIANT
} SnosHostStatus;

typedef struct {
    BfStatus execution;
    size_t index; /* transaction index or count for finalization */
} SnosHostError;

/* Pass exclusive malloc storage of capacity bytes, disjoint from all other
 * arguments. Successful results live entirely in this storage and out.
 * On any error out is empty. Never consume the arena directly or serialize
 * its pointers. A new call invalidates prior views into the same storage.
 * Error details are optional. SNOS_HOST_EXECUTION exposes the BfStatus. */
SnosHostStatus snos_host_run(BfSession *session, const SnosHostRequest *request,
                             void *arena, size_t capacity, SnosCapture *out,
                             SnosHostError *error);

#ifdef __cplusplus
}
#endif
#endif
