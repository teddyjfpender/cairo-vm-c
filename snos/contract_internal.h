#ifndef SNOS_CONTRACT_INTERNAL_H
#define SNOS_CONTRACT_INTERNAL_H
#include "os.h"
#include "hints.h"

/* While executing a loaded class, hook the very next instruction even
 * on a jump back into the static program at a PC with no hint. */
CvmError snos_contract_mode(SnosRun *run, int active);
CvmError snos_contract_hint(SnosRun *run, const CvmHint *hint, CvmHost *host);
#endif
