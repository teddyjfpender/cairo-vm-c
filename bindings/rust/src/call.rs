use crate::{
    class::text,
    error::{self, Error, Failure},
    host::{Bridge, Code, Host, Thrown},
    raw,
    receipt::{self, Receipt},
    Engine, Felt, Rules,
};
use std::{fmt, mem, panic::resume_unwind, ptr};

/// Which kind of entry point to run.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Kind {
    External = raw::CVM_EXTERNAL as isize,
    /// Its selector may be zero.
    Constructor = raw::CVM_CONSTRUCTOR as isize,
    L1Handler = raw::CVM_L1_HANDLER as isize,
}

/// Whether the call belongs to the validation of a transaction, where some syscalls
/// are forbidden and the block is shown rounded down.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Mode {
    Execute = raw::CVM_EXECUTE as isize,
    Validate = raw::CVM_VALIDATE as isize,
}

/// The block as contracts see it. Give the real one, also to validate.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Block {
    pub number: u64,
    pub timestamp: u64,
    pub sequencer: Felt,
}

/// The transaction as contracts see it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Transaction<'a> {
    pub hash: Felt,
    /// `Felt::short_string("SN_MAIN")` on mainnet.
    pub chain_id: Felt,
    pub account: Felt,
    pub nonce: Felt,
    pub signature: &'a [Felt],
    /// It only pretends to be a transaction: contracts see its version plus 2^128.
    pub simulation: bool,
    pub version: Version<'a>,
}

/// What differs between the versions of a transaction.
#[allow(clippy::large_enum_variant)] // one per transaction, and given by reference
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Version<'a> {
    V3 {
        l1_gas: Bound,
        l2_gas: Bound,
        /// `None` for transactions from before it existed.
        l1_data_gas: Option<Bound>,
        tip: u64,
        paymaster: &'a [Felt],
        nonce_da_mode: Felt,
        fee_da_mode: Felt,
        /// `account_deployment_data`
        deployment: &'a [Felt],
        proof_facts: &'a [Felt],
    },
    /// Version 0, 1 or 2. An L1 handler has version 0 and `max_fee` 0.
    Old { version: u8, max_fee: u128 },
}

/// The most that a transaction may use of a resource, and pay for a unit of it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Bound {
    pub max_amount: u64,
    pub max_price: u128,
}

impl Transaction<'_> {
    /// `bounds` gets the bounds that the result points to.
    fn raw(&self, bounds: &mut [raw::CvmBound; 3]) -> raw::CvmTxInfo {
        const NAMES: [Felt; 3] = [
            Felt::short_string("L1_GAS"),
            Felt::short_string("L2_GAS"),
            Felt::short_string("L1_DATA"),
        ];
        let zero = Felt::ZERO.raw();
        let mut out = raw::CvmTxInfo {
            version: zero,
            account: self.account.raw(),
            max_fee: zero,
            signature: Felt::pointer(self.signature),
            signature_count: self.signature.len(),
            hash: self.hash.raw(),
            chain_id: self.chain_id.raw(),
            nonce: self.nonce.raw(),
            bounds: ptr::null(),
            bound_count: 0,
            tip: zero,
            paymaster: ptr::null(),
            paymaster_count: 0,
            nonce_da_mode: zero,
            fee_da_mode: zero,
            deployment: ptr::null(),
            deployment_count: 0,
            proof_facts: ptr::null(),
            proof_fact_count: 0,
        };
        let version = match self.version {
            Version::Old { version, max_fee } => {
                out.max_fee = Felt::from(max_fee).raw();
                version
            }
            Version::V3 {
                l1_gas,
                l2_gas,
                l1_data_gas,
                tip,
                paymaster,
                nonce_da_mode,
                fee_da_mode,
                deployment,
                proof_facts,
            } => {
                let all = [Some(l1_gas), Some(l2_gas), l1_data_gas];
                for ((to, bound), name) in bounds.iter_mut().zip(all).zip(NAMES) {
                    let Some(bound) = bound else { break };
                    *to = raw::CvmBound {
                        resource: name.raw(),
                        max_amount: Felt::from(bound.max_amount).raw(),
                        max_price: Felt::from(bound.max_price).raw(),
                    };
                    out.bound_count += 1;
                }
                out.bounds = bounds.as_ptr();
                out.tip = Felt::from(tip).raw();
                out.paymaster = Felt::pointer(paymaster);
                out.paymaster_count = paymaster.len();
                out.nonce_da_mode = nonce_da_mode.raw();
                out.fee_da_mode = fee_da_mode.raw();
                out.deployment = Felt::pointer(deployment);
                out.deployment_count = deployment.len();
                out.proof_facts = Felt::pointer(proof_facts);
                out.proof_fact_count = proof_facts.len();
                3
            }
        };
        out.version.limb = [version.into(), 0, self.simulation.into(), 0];
        out
    }
}

/// One call from outside, and everything that contracts can ask about it.
///
/// Write every field: there is no `Default`, so that the compiler finds what you
/// forgot. `None` says that you have no answer. A contract that asks for it then
/// gets no verdict, and the error names the field. Without `caller` it does not
/// compile:
/// ```compile_fail,E0063
/// # use cairo_vm_c::*;
/// # fn f(rules: &Rules, code: &Code, contract: Felt, selector: Felt) {
/// let call = Call {
///     rules, code, class_hash: Felt::ZERO, mode: Mode::Execute, kind: Kind::External,
///     contract, selector, args: &[], gas: 1_000_000, steps: None,
///     block: None, tx: None, seed: None, count_holes: false,
/// };
/// # }
/// ```
#[derive(Clone, Copy, Debug)]
pub struct Call<'a> {
    pub rules: &'a Rules,
    /// The class of `contract`. The library does not look it up.
    pub code: &'a Code,
    /// The hash of that class. The receipt and the text of a revert show it. Zero if
    /// you do not care.
    pub class_hash: Felt,
    pub mode: Mode,
    pub kind: Kind,
    /// The address of the contract, never zero.
    pub contract: Felt,
    /// [`Felt::selector`] of the name of the entry point.
    pub selector: Felt,
    /// Who calls. Zero for the calls that a transaction begins with.
    pub caller: Felt,
    pub args: &'a [Felt],
    /// The gas that the call may use, with its entry charge.
    pub gas: u64,
    /// The steps that all calls metered by steps may use together.
    pub steps: Option<u64>,
    pub block: Option<&'a Block>,
    pub tx: Option<&'a Transaction<'a>>,
    /// Fresh random bytes, for contracts that need a random curve point. Nobody may
    /// be able to predict them.
    pub seed: Option<[u8; 32]>,
    /// Count the memory holes of calls metered by gas too. That makes them slower.
    pub count_holes: bool,
}

pub use crate::raw::CvmLimits as Limits;

impl Limits {
    /// For calls that use all the gas or steps of a transaction. A worker with
    /// them reserves about 5 GB of address space per depth and keeps what its calls
    /// touched, so make one when a call ends with
    /// [`Reason::Limit`](crate::Reason::Limit), and drop it after.
    pub fn large() -> Limits {
        // SAFETY: a constant of the C code.
        unsafe { raw::cvm_large_limits }
    }
}

/// The memory that runs calls, one after another. Give each thread its own.
///
/// It can move to another thread, but two threads cannot share it:
/// ```compile_fail,E0277
/// fn share<T: Sync>() {}
/// share::<cairo_vm_c::Worker>();
/// ```
pub struct Worker {
    raw: *mut raw::CvmWorker,
    engine: Engine, // dropped after the worker
    last: Option<Last>,
}

/// What `revert_text` needs of the last call. Its pointers lead into the worker's
/// own memory, which stays as it is until the next call.
struct Last {
    receipt: raw::CvmReceipt,
    rules: raw::CvmRules,
    mode: Mode,
    kind: Kind,
}

// SAFETY: a worker has memory of its own and an engine that threads may share. It
// keeps nothing that belongs to a thread. It is not `Sync`: cvm_worker_call writes.
unsafe impl Send for Worker {}

impl Drop for Worker {
    fn drop(&mut self) {
        // SAFETY: made by cvm_worker_create, and no call is running: that borrows
        // the worker.
        unsafe { raw::cvm_worker_destroy(self.raw) }
    }
}

impl fmt::Debug for Worker {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Worker({:p})", self.raw)
    }
}

impl Worker {
    /// A worker with the default limits.
    pub fn new(engine: &Engine) -> Result<Worker, Error> {
        Worker::with_limits(engine, &Limits::default())
    }

    pub fn with_limits(engine: &Engine, limits: &Limits) -> Result<Worker, Error> {
        let mut out = ptr::null_mut();
        // SAFETY: an engine that this worker keeps alive, limits, and room for the
        // result.
        match unsafe { raw::cvm_worker_create(engine.pointer(), limits, &mut out) } {
            raw::CVM_OK => Ok(Worker {
                raw: out,
                engine: engine.clone(),
                last: None,
            }),
            // SAFETY: the same limits. The name is a constant of the C code.
            raw::CVM_OPERAND => Err(Error::BadLimits {
                field: unsafe { text(raw::cvm_limits_fault(limits)) }.unwrap_or("limits"),
            }),
            _ => Err(Error::OutOfMemory),
        }
    }

    /// Run one call and everything below it.
    ///
    /// A receipt is a verdict, also about a call that failed: see
    /// [`Outcome`](crate::Outcome). An error means that there is none, and that
    /// nobody may be charged. Your state is never changed: after a call that
    /// returned, make the [`changes`](crate::Output::changes).
    ///
    /// # Panics
    /// Only if `host` does: its panic goes on here.
    pub fn call<H: Host + ?Sized>(
        &mut self,
        host: &mut H,
        call: &Call<'_>,
    ) -> Result<Receipt, Error> {
        self.last = None;
        let prices = call.rules.syscalls.raw();
        let rules = call.rules.raw(&prices);
        let block = call.block.map(|block| raw::CvmBlockInfo {
            number: block.number,
            timestamp: block.timestamp,
            sequencer: block.sequencer.raw(),
        });
        let none = Felt::ZERO.raw();
        let mut bounds = [raw::CvmBound {
            resource: none,
            max_amount: none,
            max_price: none,
        }; 3];
        let tx = call.tx.map(|tx| tx.raw(&mut bounds));
        let mut bridge = Bridge {
            host,
            engine: &self.engine,
            classes: Vec::new(),
            thrown: None,
        };
        let callbacks = bridge.callbacks();
        let request = raw::CvmRequest {
            rules: &rules,
            host: &callbacks,
            code: call.code.raw(),
            class_hash: call.class_hash.raw(),
            mode: call.mode as u64,
            kind: call.kind as u64,
            selector: call.selector.raw(),
            caller: call.caller.raw(),
            contract: call.contract.raw(),
            args: Felt::pointer(call.args),
            count: call.args.len(),
            gas: call.gas,
            steps: call.steps.unwrap_or(0),
            block: block.as_ref().map_or(ptr::null(), ptr::from_ref),
            tx: tx.as_ref().map_or(ptr::null(), ptr::from_ref),
            flags: if call.count_holes {
                raw::CVM_COUNT_HOLES
            } else {
                0
            },
            seed: call.seed.unwrap_or([0; 32]),
        };
        let mut receipt = raw::CvmReceipt::default();
        // SAFETY: the request points to locals and to what `call` borrows. The host
        // and the bridge live until here, and the bridge holds every class that the
        // host gives. `&mut self` keeps everybody else from this worker.
        let status = unsafe { raw::cvm_worker_call(self.raw, &request, &mut receipt) };
        let stop = match bridge.thrown.take() {
            Some(Thrown::Panic(panic)) => resume_unwind(panic),
            Some(Thrown::Stop(stop)) => Some(stop),
            None => None,
        };
        // SAFETY: the receipt of this worker's last call.
        unsafe {
            match status {
                raw::CVM_RETURNED | raw::CVM_PANICKED | raw::CVM_ENDED => {
                    self.last = Some(Last {
                        receipt,
                        rules: raw::CvmRules {
                            syscalls: ptr::null(),
                            ..rules
                        },
                        mode: call.mode,
                        kind: call.kind,
                    });
                    Ok(receipt::read(self.raw, &receipt, call.gas))
                }
                raw::CVM_BAD_REQUEST => Err(Error::BadCall {
                    field: text(receipt.failure.field).unwrap_or("worker"),
                    syscall: Some(Felt::wrap(receipt.failure.syscall))
                        .filter(|&name| name != Felt::ZERO)
                        .and_then(crate::Syscall::from_selector),
                }),
                _ => {
                    let failure = Failure::read(&receipt.failure);
                    let calls = receipt::calls(self.raw, receipt.calls);
                    Err(error::without_verdict(status, failure, calls, stop))
                }
            }
        }
    }

    /// The error text that Starknet writes into the receipt of a transaction whose
    /// last call was the last one of this worker. Its hash is a part of the block.
    ///
    /// `strip_vm_frames` is the constant `strip_vm_frames_in_sierra_gas` of the
    /// protocol version, true since 0.14.3.
    ///
    /// `None` if that call did not fail, or if the text needs what this library
    /// does not know: some operands of a Cairo instruction that failed, a hint of an
    /// old class that failed, some malformed syscalls, or the error message of an old
    /// class. Then run the transaction on your other VM. Code from the Sierra
    /// compiler causes none of these.
    pub fn revert_text(&self, strip_vm_frames: bool) -> Option<String> {
        const SIZE: usize = 1 << 20; // only what is written becomes real memory
        let last = self.last.as_ref()?;
        // SAFETY: a request is integers, raw pointers and optional functions, so zero
        // is a value of each. revert_text reads mode, kind and the limits.
        let mut request: raw::CvmRequest = unsafe { mem::zeroed() };
        request.rules = &last.rules;
        request.mode = last.mode as u64;
        request.kind = last.kind as u64;
        let mut out = vec![0_u8; SIZE];
        // SAFETY: room of this size, and the receipt of the last call of this worker.
        let count = unsafe {
            raw::revert_text(
                out.as_mut_ptr().cast(),
                SIZE,
                self.raw,
                &request,
                &last.receipt,
                strip_vm_frames.into(),
            )
        };
        out.truncate(count);
        String::from_utf8(out).ok().filter(|text| !text.is_empty())
    }
}
