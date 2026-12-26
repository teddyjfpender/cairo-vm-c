#ifndef CVM_INFO_H
#define CVM_INFO_H
/* What GetExecutionInfo shows, cell by cell. These three lists are the only
 * place that knows the layout: checks, sizes, offsets and the writer come from
 * them. FELT and WORD take one cell. LIST(array, count) takes two, where it
 * starts and ends. BOUNDS is a list of three cells each. LATER and LATER_LIST
 * came with version 3 transactions and are zeros in older ones. */
#include "worker.h"

#define BLOCK_CELLS(WORD,FELT) \
    WORD(number) WORD(timestamp) FELT(sequencer)

#define TX_CELLS(FELT,LIST,BOUNDS,LATER,LATER_LIST) \
    FELT(version) FELT(account) FELT(max_fee) \
    LIST(signature,signature_count) \
    FELT(hash) FELT(chain_id) FELT(nonce) \
    BOUNDS(bounds,bound_count) \
    LATER(tip) \
    LATER_LIST(paymaster,paymaster_count) \
    LATER(nonce_da_mode) LATER(fee_da_mode) \
    LATER_LIST(deployment,deployment_count) \
    LATER_LIST(proof_facts,proof_fact_count)

#define CALL_CELLS(POINTER,FELT) \
    POINTER(BLOCK_AT) POINTER(TX_AT) FELT(caller) FELT(contract) FELT(selector)

#define ONE(x) +1
#define TWO(x,n) +2
enum {
    BLOCK_SIZE = 0 BLOCK_CELLS(ONE,ONE),
    TX_SIZE = 0 TX_CELLS(ONE,TWO,TWO,ONE,TWO),
    CALL_SIZE = 0 CALL_CELLS(ONE,ONE),
    /* One segment holds block, transaction, call and then the arrays. */
    BLOCK_AT = 0,
    TX_AT = BLOCK_AT+BLOCK_SIZE,
    CVM_INFO_AT = TX_AT+TX_SIZE,
    ARRAYS_AT = CVM_INFO_AT+CALL_SIZE
};

/* Fails to compile if the condition is false. */
#define ENSURE(name,condition) typedef char name[(condition) ? 1 : -1]

ENSURE(block_has_3_cells,BLOCK_SIZE == 3);
ENSURE(tx_has_19_cells,TX_SIZE == 19);
ENSURE(call_has_5_cells,CALL_SIZE == 5);

/* No field of the two structs is missing in its list. */
#define BYTES_FELT(x) +sizeof(Felt)
#define BYTES_WORD(x) +sizeof(CvmWord)
#define BYTES_LIST(x,n) +sizeof(void *)+sizeof(size_t)
ENSURE(block_list_is_complete,
       sizeof(CvmBlockInfo) == 0 BLOCK_CELLS(BYTES_WORD,BYTES_FELT));
ENSURE(tx_list_is_complete,
       sizeof(CvmTxInfo) == 0 TX_CELLS(BYTES_FELT,BYTES_LIST,BYTES_LIST,BYTES_FELT,BYTES_LIST));

#endif
