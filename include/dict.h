#ifndef CVM_DICT_H
#define CVM_DICT_H

#include "cvm.h"

/* Opt in once during setup. keys bounds the number of distinct
 * (dictionary, key) pairs in one run. accesses bounds the number of
 * records in any one squash. Both limits may be zero. Positive segments
 * match cairo-lang-runner's no_temporary_segments mode. The reservation
 * survives cvm_reset, which clears all mappings and squash cursors.
 * cvm_free releases the reservation. */
CvmError cvm_dict_reserve(Cvm *vm, size_t keys, size_t accesses);

#endif
