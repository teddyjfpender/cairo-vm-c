#ifndef CVM_CIRCUIT_H
#define CVM_CIRCUIT_H

#include "cvm.h"

/* Typed U256InvModN witness, using 128-bit limbs in CASM order.
 * A zero return rejects malformed operands or a zero modulus. Otherwise
 * the return value is a six-bit write mask. An inverse leaves out[1]
 * (g1_option) untouched, including when it aliases an input. */
int cvm_invmod256(Felt out[6], const Felt in[4]);

/* Reserve once before EvalCircuit hints. The limit is the combined
 * add and multiply count of the largest single evaluation. cvm_free
 * releases the buffer, which is reusable across calls and resets. */
CvmError cvm_circuit_reserve(Cvm *vm, size_t gates);
CvmError cvm_eval_circuit(Cvm *vm, CvmAddr add, CvmWord n_add,
                          CvmAddr mul, CvmWord n_mul);

#endif
