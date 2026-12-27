//! Typed adapter for starknet_api 0.21.0-rc.1. Uses no Rust Blockifier code.
//! The caller must bind every Declare's ClassInfo to its verified class and
//! compiled hashes in Parent::resolve before calling execute_verified.
use blockifier_c::{
    self as bf, Block, Candidate, Config, Engine, Felt, Gas, Kind, Parent, Prices, Transaction,
};
use starknet_api::{
    block::{BlockInfo, GasPriceVector, StarknetVersion},
    core::{ChainId, ContractAddress},
    executable_transaction::AccountTransaction,
    transaction::{
        fields::ValidResourceBounds, DeclareTransaction, DeployAccountTransaction,
        InvokeTransaction, TransactionVersion,
    },
};
use starknet_types_core::felt::Felt as Field;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    UnsupportedBlock,
    UnsupportedTransaction(usize),
    HashMismatch(usize),
    Execution(bf::Error),
}

pub fn felt(value: Field) -> Felt {
    let b = value.to_bytes_le();
    Felt::from_limbs(std::array::from_fn(|i| {
        u64::from_le_bytes(b[i * 8..(i + 1) * 8].try_into().unwrap())
    }))
    .unwrap() // both are below the same prime
}

fn price(n: u128) -> Felt {
    Felt::from(n)
}

fn prices(p: &GasPriceVector) -> Prices {
    Prices {
        l1: price(p.l1_gas_price.get().0),
        l2: price(p.l2_gas_price.get().0),
        data: price(p.l1_data_gas_price.get().0),
    }
}

pub fn block(
    info: &BlockInfo,
    chain: &ChainId,
    strk: ContractAddress,
    eth: ContractAddress,
) -> Result<Block, Error> {
    if info.starknet_version != StarknetVersion::V0_14_4 {
        return Err(Error::UnsupportedBlock);
    }
    Ok(Block {
        chain_id: felt(Field::try_from(chain).map_err(|_| Error::UnsupportedBlock)?),
        sequencer: felt(info.sequencer_address.into()),
        strk: felt(strk.into()),
        eth: felt(eth.into()),
        strk_prices: prices(&info.gas_prices.strk_gas_prices),
        eth_prices: prices(&info.gas_prices.eth_gas_prices),
        number: info.block_number.0,
        timestamp: info.block_timestamp.0,
        blob: i32::from(info.use_kzg_da),
    })
}

fn words(values: &[Field]) -> Vec<Felt> {
    values.iter().copied().map(felt).collect()
}

// Own the translated spans separately from their borrowed C views. An
// upstream Felt can be stored in Montgomery form. Never cast its bytes.
struct Spans {
    calldata: Vec<Felt>,
    signature: Vec<Felt>,
}

fn convert(tx: &AccountTransaction) -> Option<(Transaction<'static>, Spans)> {
    if tx.version() != TransactionVersion::THREE {
        return None;
    }
    let ValidResourceBounds::AllResources(bounds) = tx.resource_bounds() else {
        return None;
    };
    if !tx.paymaster_data().is_empty() {
        return None;
    }
    let mut input = Transaction {
        sender: felt(tx.sender_address().into()),
        nonce: felt(tx.nonce().0),
        nonce_da: tx.nonce_data_availability_mode() as u64,
        fee_da: tx.fee_data_availability_mode() as u64,
        tip: tx.tip().0,
        bounds: Gas {
            l1: bounds.l1_gas.max_amount.0,
            l2: bounds.l2_gas.max_amount.0,
            data: bounds.l1_data_gas.max_amount.0,
        },
        prices: Prices {
            l1: price(bounds.l1_gas.max_price_per_unit.0),
            l2: price(bounds.l2_gas.max_price_per_unit.0),
            data: price(bounds.l1_data_gas.max_price_per_unit.0),
        },
        ..Transaction::default()
    };
    let calldata = match tx {
        AccountTransaction::Invoke(t) => {
            let InvokeTransaction::V3(v) = &t.tx else {
                return None;
            };
            if !v.account_deployment_data.is_empty() || !v.proof_facts.is_empty() {
                return None;
            }
            words(&v.calldata.0)
        }
        AccountTransaction::Declare(t) => {
            let DeclareTransaction::V3(v) = &t.tx else {
                return None;
            };
            if !v.account_deployment_data.is_empty() {
                return None;
            }
            input.kind = Kind::Declare;
            input.class_hash = felt(v.class_hash.0);
            input.compiled_hash = felt(v.compiled_class_hash.0);
            Vec::new()
        }
        AccountTransaction::DeployAccount(t) => {
            let DeployAccountTransaction::V3(v) = &t.tx else {
                return None;
            };
            input.kind = Kind::DeployAccount;
            input.class_hash = felt(v.class_hash.0);
            input.salt = felt(v.contract_address_salt.0);
            words(&v.constructor_calldata.0)
        }
    };
    Some((
        input,
        Spans {
            calldata,
            signature: words(&tx.signature().0),
        },
    ))
}

/// The snapshot and class registry must be immutable for the whole call.
/// All effects remain private until receipt hashes match the supplied payload.
pub fn execute_verified<'a>(
    engine: &Engine,
    parent: &dyn Parent<'a>,
    block: &Block,
    old: Option<Field>,
    config: &Config,
    payload: &[AccountTransaction],
) -> Result<Candidate, Error> {
    verified(payload, |inputs| {
        bf::run(engine, parent, block, old.map(felt), config, inputs).map(|c| (c, ()))
    })
    .map(|(c, ())| c)
}

/// The worker pool must observe the same parent throughout execution.
pub fn execute_verified_parallel<'a>(
    engine: &Engine,
    parent: &(dyn Parent<'a> + Sync),
    block: &Block,
    old: Option<Field>,
    config: &Config,
    payload: &[AccountTransaction],
    workers: usize,
) -> Result<Candidate, Error> {
    verified(payload, |inputs| {
        bf::run_parallel(
            engine,
            parent,
            block,
            old.map(felt),
            config,
            inputs,
            workers,
        )
    })
    .map(|(c, _)| c)
}

/// As above, preserving the complete ordered revert diagnostics for receipts.
pub fn execute_verified_report<'a>(
    engine: &Engine,
    parent: &(dyn Parent<'a> + Sync),
    block: &Block,
    old: Option<Field>,
    config: &Config,
    payload: &[AccountTransaction],
    workers: usize,
) -> Result<bf::CandidateReport, Error> {
    let (candidate, (stats, reverts)) = verified(payload, |inputs| {
        bf::run_parallel_with_reverts(
            engine,
            parent,
            block,
            old.map(felt),
            config,
            inputs,
            workers,
        )
        .map(|r| (r.candidate, (r.stats, r.reverts)))
    })?;
    Ok(bf::CandidateReport {
        candidate,
        stats,
        reverts,
    })
}

fn verified<T>(
    payload: &[AccountTransaction],
    run: impl FnOnce(&[Transaction<'_>]) -> Result<(Candidate, T), bf::Error>,
) -> Result<(Candidate, T), Error> {
    let (inputs, buffers): (Vec<_>, Vec<_>) = payload
        .iter()
        .enumerate()
        .map(|(i, t)| convert(t).ok_or(Error::UnsupportedTransaction(i)))
        .collect::<Result<Vec<_>, _>>()?
        .into_iter()
        .unzip();
    let inputs: Vec<_> = inputs
        .into_iter()
        .zip(&buffers)
        .map(|(input, data)| Transaction {
            calldata: &data.calldata,
            signature: &data.signature,
            ..input
        })
        .collect();
    let (result, extra) = run(&inputs).map_err(Error::Execution)?;
    if result.receipts.len() != payload.len() {
        return Err(Error::HashMismatch(
            result.receipts.len().min(payload.len()),
        ));
    }
    for (i, (receipt, tx)) in result.receipts.iter().zip(payload).enumerate() {
        if receipt.hash != felt(tx.tx_hash().0) {
            return Err(Error::HashMismatch(i));
        }
    }
    Ok((result, extra))
}
