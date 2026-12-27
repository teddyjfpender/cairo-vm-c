#ifndef TEST_SHOWN_H
#define TEST_SHOWN_H
/* A second opinion on GetExecutionInfo. It reads the memory of a finished call
 * the way a contract does: it finds the answers among the syscalls, follows
 * every pointer and compares every cell. The layout here is written down from
 * core::starknet::info in Cairo's library, not taken from src/info.h. */
#include "engine.h"

/* What this call should have seen: the block, the transaction, itself. NULL
 * if all its answers show that, else the first cell that does not. *asked
 * counts the answers. */
const char *shown(const CvmWitness *seen, const CvmBlockInfo *block, const CvmTxInfo *tx,
                  const CvmCall *call, size_t *asked);
#endif
