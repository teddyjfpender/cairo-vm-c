#ifndef REVERT_TEXT_H
#define REVERT_TEXT_H
/* The error text of a failed call as Starknet writes it into the receipt of the
 * transaction. Its hash is part of the receipt commitment, so every letter
 * counts: tests/starknet.c compares this one with Starknet's own. Copy it. */
#include "engine.h"

/* Write the text for the last call of w, which gave r for q, and return its
 * length. strip is the constant strip_vm_frames_in_sierra_gas of the protocol
 * version, 1 since 0.14.3. The result is 0 if there is no failure, if out is too
 * small, or if the text needs what a receipt does not have:
 * - the operands of a Cairo instruction that failed (CVM_WHY_VM). Starknet
 *   prints them, with the segment numbers of the Rust VM if they are pointers.
 *   Code that the Sierra compiler made does not fail like this;
 * - a malformed request, which compiled code cannot make either, except for a
 *   message to a felt that is no L1 address.
 * Long panic reasons and call stacks follow Starknet's truncation rules. */
size_t revert_text(char *out, size_t size, const CvmWorker *w,
                   const CvmRequest *q, const CvmReceipt *r, int strip);
/* For an account validation entry point that panicked or returned invalid
 * data. The caller has already checked the expected VALID result. */
size_t validation_text(char *out, size_t size, const CvmWorker *w, int legacy);
#endif
