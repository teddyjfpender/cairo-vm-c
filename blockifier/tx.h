#ifndef BLOCKIFIER_TX_H
#define BLOCKIFIER_TX_H

#include <stddef.h>
#include "curve.h"
#include "fee.h"

#define BF_INVOKE 1UL
#define BF_DECLARE 2UL
#define BF_DEPLOY_ACCOUNT 3UL
#define BF_L1_HANDLER 4UL
#define BF_DEPLOY 5UL

/* Zero-initialize before use. All fields not used by this transaction
 * variant must be zero or empty. Version excludes the query bit.
 * sender is the called contract for invoke v0 and L1 handlers and the
 * derived address for deployments. calldata includes the L1 origin for a
 * handler and contains just the constructor arguments for deployments.
 * Signature and paid_fee_on_l1 are checked but not signed fields. */
typedef struct {
    unsigned long kind, version, query;
    Felt sender, nonce, selector, class_hash, compiled_class_hash, salt;
    Felt max_fee, paid_fee_on_l1;
    const Felt *calldata, *signature, *paymaster_data;
    const Felt *account_deployment_data, *proof_facts;
    size_t calldata_len, signature_len, paymaster_data_len;
    size_t account_deployment_data_len, proof_facts_len;
    unsigned long tip, nonce_da_mode, fee_da_mode, l1_only;
    BfGas bounds;
    BfPrices max_prices;
} BfTx;

/* Structural validation. bf_tx_hash additionally verifies the deployment
 * address. Neither operation executes the account or validates signatures.
 * All functions except bf_tx_fee_mode return 1 on success, 0 on invalid
 * input. Output is unchanged on failure. A NULL table is supported. */
int bf_tx_valid(const BfTx *tx);
int bf_tx_fee_mode(const BfTx *tx);
int bf_tx_hash(Felt *out, const BfTx *tx, const Felt *chain_id,
               const CvmPedersenTable *table);
int bf_contract_address(Felt *out, const Felt *deployer, const Felt *salt,
                        const Felt *class_hash, const Felt *args, size_t count,
                        const CvmPedersenTable *table);
int bf_selector(Felt *out, const char *name);
int bf_balance_key(Felt *out, const Felt *account, const CvmPedersenTable *table);

/* Archive comparison only. Live admission uses bf_tx_hash. */
int bf_tx_matches_archive(const Felt *expected, const BfTx *tx, const Felt *chain_id,
                          unsigned long block, const CvmPedersenTable *table);

#endif
