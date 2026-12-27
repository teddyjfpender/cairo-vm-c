#ifndef BF_FEE_INTERNAL_H
#define BF_FEE_INTERNAL_H
#include "fee.h"

/* Format one failed postcheck using the original bill and balances. */
size_t bf_fee_post_text(char out[256], BfFeeStatus status, const BfFeeSpec *spec,
                        const BfBill *bill, const Felt *low, const Felt *high);
#endif
