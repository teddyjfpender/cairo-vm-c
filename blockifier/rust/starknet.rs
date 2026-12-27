//! Typed adapter for starknet_api 0.21.0-rc.1. Uses no Rust Blockifier code.
//! The caller must bind every Declare's ClassInfo to its verified class and
//! compiled hashes in Parent::resolve before calling execute_verified.
use blockifier_c::{
    self as bf, Block, Candidate, Config, Engine, Felt, Gas, Kind, Parent, Prices, Transaction,
};
use starknet_api::{
    block::{BlockInfo, GasPriceVector},
    core::{ChainId, ContractAddress},
    executable_transaction::{AccountTransaction, L1HandlerTransaction, Transaction as Executable},
    transaction::{
        fields::ValidResourceBounds, DeclareTransaction, DeployAccountTransaction,
        InvokeTransaction, TransactionVersion,
    },
};
use starknet_types_core::felt::Felt as Field;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    /// The text of the inner value names the version.
    UnsupportedVersion(bf::UnknownVersion),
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

pub fn version(info: &BlockInfo) -> Result<bf::Version, Error> {
    bf::Version::new(&info.starknet_version.to_string()).map_err(Error::UnsupportedVersion)
}

pub fn block(
    info: &BlockInfo,
    chain: &ChainId,
    strk: ContractAddress,
    eth: ContractAddress,
) -> Result<Block, Error> {
    Ok(Block {
        version: version(info)?,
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

// Borrow the caller's native words until the complete checked batch can
// be translated into one contiguous allocation. Never cast their bytes:
// the upstream field type can use a Montgomery representation.
struct Spans<'a> {
    calldata: &'a [Field],
    signature: &'a [Field],
}

// Borrow either form of the native payload without cloning ClassInfo or
// converting an account-only batch into a second array of transactions.
mod sealed {
    pub trait Sealed {}
    impl Sealed for super::AccountTransaction {}
    impl Sealed for super::Executable {}
}
pub trait Envelope: sealed::Sealed {
    fn as_envelope(&self) -> EnvelopeRef<'_>;
}

#[derive(Clone, Copy)]
pub enum EnvelopeRef<'a> {
    Account(&'a AccountTransaction),
    Handler(&'a L1HandlerTransaction),
}

impl Envelope for AccountTransaction {
    fn as_envelope(&self) -> EnvelopeRef<'_> {
        EnvelopeRef::Account(self)
    }
}

impl Envelope for Executable {
    fn as_envelope(&self) -> EnvelopeRef<'_> {
        match self {
            Executable::Account(t) => EnvelopeRef::Account(t),
            Executable::L1Handler(t) => EnvelopeRef::Handler(t),
        }
    }
}

fn convert(tx: EnvelopeRef<'_>) -> Option<(Transaction<'static>, Spans<'_>)> {
    let t = match tx {
        EnvelopeRef::Account(account) => return account_input(account),
        EnvelopeRef::Handler(handler) => handler,
    };
    // Admission of the message, including its nonce and payment, is
    // authenticated by the node's L1 provider. Never synthesize a fee.
    if t.tx.version != TransactionVersion::ZERO
        || t.paid_fee_on_l1.0 == 0
        || t.tx.calldata.0.is_empty()
    {
        return None;
    }
    Some((
        Transaction {
            kind: Kind::L1Handler {
                selector: felt(t.tx.entry_point_selector.0),
                paid_fee_on_l1: t.paid_fee_on_l1.0,
            },
            sender: felt(t.tx.contract_address.into()),
            nonce: felt(t.tx.nonce.0),
            ..Default::default()
        },
        Spans {
            calldata: &t.tx.calldata.0,
            signature: &[],
        },
    ))
}

fn account_input(tx: &AccountTransaction) -> Option<(Transaction<'static>, Spans<'_>)> {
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
    let spans = match tx {
        AccountTransaction::Invoke(t) => {
            let InvokeTransaction::V3(v) = &t.tx else {
                return None;
            };
            if !v.account_deployment_data.is_empty() || !v.proof_facts.is_empty() {
                return None;
            }
            Spans {
                calldata: &v.calldata.0,
                signature: &v.signature.0,
            }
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
            Spans {
                calldata: &[],
                signature: &v.signature.0,
            }
        }
        AccountTransaction::DeployAccount(t) => {
            let DeployAccountTransaction::V3(v) = &t.tx else {
                return None;
            };
            input.kind = Kind::DeployAccount;
            input.class_hash = felt(v.class_hash.0);
            input.salt = felt(v.contract_address_salt.0);
            Spans {
                calldata: &v.constructor_calldata.0,
                signature: &v.signature.0,
            }
        }
    };
    Some((input, spans))
}

/// The snapshot and class registry must be immutable for the whole call.
/// All effects remain private until receipt hashes match the supplied payload.
pub fn execute_verified<'a>(
    engine: &Engine,
    parent: &dyn Parent<'a>,
    block: &Block,
    old: Option<Field>,
    config: &Config,
    payload: &[impl Envelope],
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
    payload: &[impl Envelope],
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
    session: &mut bf::Session<'_>,
    parent: &(dyn Parent<'a> + Sync),
    block: &Block,
    old: Option<Field>,
    config: &Config,
    payload: &[impl Envelope],
    workers: usize,
) -> Result<bf::CandidateReport, Error> {
    let (candidate, (stats, reverts)) = verified(payload, |inputs| {
        session
            .run(parent, block, old.map(felt), config, inputs, workers)
            .map(|r| (r.candidate, (r.stats, r.reverts)))
    })?;
    Ok(bf::CandidateReport {
        candidate,
        stats,
        reverts,
    })
}

fn verified<T>(
    payload: &[impl Envelope],
    run: impl FnOnce(&[Transaction<'_>]) -> Result<(Candidate, T), bf::Error>,
) -> Result<(Candidate, T), Error> {
    let local = |index| {
        Error::Execution(bf::Error {
            index,
            reason: bf::Failure::Local,
        })
    };
    let mut data = Vec::new();
    let mut inputs: Vec<Transaction<'_>> = Vec::new();
    let mut spans = Vec::new();
    inputs
        .try_reserve_exact(payload.len())
        .map_err(|_| local(0))?;
    spans
        .try_reserve_exact(payload.len())
        .map_err(|_| local(0))?;
    let mut size = 0usize;
    for (i, tx) in payload.iter().enumerate() {
        let (input, words) = convert(tx.as_envelope()).ok_or(Error::UnsupportedTransaction(i))?;
        size = size
            .checked_add(words.calldata.len())
            .and_then(|n| n.checked_add(words.signature.len()))
            .ok_or_else(|| local(i))?;
        inputs.push(input);
        spans.push(words);
    }
    data.try_reserve_exact(size).map_err(|_| local(0))?;
    for words in &spans {
        data.extend(words.calldata.iter().copied().map(felt));
        data.extend(words.signature.iter().copied().map(felt));
    }
    // No pointers are installed before the final write. Split in the same
    // order as above, including the empty spans of Declare and L1Handler.
    let mut tail = data.as_slice();
    for (input, words) in inputs.iter_mut().zip(spans) {
        (input.calldata, tail) = tail.split_at(words.calldata.len());
        (input.signature, tail) = tail.split_at(words.signature.len());
    }
    debug_assert!(tail.is_empty());
    let (result, extra) = run(&inputs).map_err(Error::Execution)?;
    if result.receipts.len() != payload.len() {
        return Err(Error::HashMismatch(
            result.receipts.len().min(payload.len()),
        ));
    }
    for (i, (receipt, tx)) in result.receipts.iter().zip(payload).enumerate() {
        let expected = match tx.as_envelope() {
            EnvelopeRef::Account(t) => t.tx_hash(),
            EnvelopeRef::Handler(t) => t.tx_hash,
        };
        if receipt.hash != felt(expected.0) {
            return Err(Error::HashMismatch(i));
        }
    }
    Ok((result, extra))
}
