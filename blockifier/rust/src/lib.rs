//! Ordered V3 account and L1 handler candidate execution against a borrowed parent snapshot.
//! The candidate owns all outputs. A reader fault, rejected payload or
//! exhausted block drops every staged receipt and write.
#[cfg(feature = "casm")]
pub mod casm;
mod class;
#[cfg(feature = "casm")]
pub mod legacy;

pub use cairo_vm_c::{Builtin, ClassError, Entry, Felt, Kind as EntryKind};
pub use class::{Class, Engine};

use cairo_vm_c::raw;
use std::{
    ffi::{c_char, c_void},
    fmt,
    mem::size_of,
    panic::{catch_unwind, AssertUnwindSafe},
    ptr,
};

#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct Gas {
    pub l1: u64,
    pub l2: u64,
    pub data: u64,
}
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Prices {
    pub l1: Felt,
    pub l2: Felt,
    pub data: Felt,
}

/// The exact `starknet_version` of a block's header. It chooses all rules, limits and
/// prices. [`Version::new`] gives only versions whose candidates can be executed here.
/// The default is empty: every call refuses it.
#[repr(transparent)]
#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub struct Version([u8; 16]);

/// A version without rules in this crate. Its text names the version.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct UnknownVersion(Version);

impl Version {
    pub fn new(name: &str) -> Result<Self, UnknownVersion> {
        let mut raw = [0; 16];
        // A name that is too long loses the zero at its end, and C refuses it.
        for (to, from) in raw.iter_mut().zip(name.bytes()) {
            *to = if from == 0 { b'?' } else { from };
        }
        let version = Self(raw);
        match version.fault() {
            None => Ok(version),
            Some(_) => Err(UnknownVersion(version)),
        }
    }

    fn fault(self) -> Option<String> {
        let block = Block {
            version: self,
            ..Default::default()
        };
        let mut text = [0_u8; 160];
        // SAFETY: C reads the block, and writes a line with a zero at its end into text.
        unsafe { bf_version_fault(&block, 0, text.as_mut_ptr().cast()).as_ref() }?;
        let n = text.iter().position(|&b| b == 0)?;
        Some(String::from_utf8_lossy(&text[..n]).into_owned())
    }
}

impl fmt::Display for UnknownVersion {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.0.fault().unwrap_or_default())
    }
}

impl fmt::Debug for UnknownVersion {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Display::fmt(self, f)
    }
}

impl std::error::Error for UnknownVersion {}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Block {
    pub chain_id: Felt,
    pub sequencer: Felt,
    pub strk: Felt,
    pub eth: Felt,
    pub strk_prices: Prices,
    pub eth_prices: Prices,
    pub number: u64,
    pub timestamp: u64,
    pub blob: i32,
    pub version: Version,
}

#[derive(Clone, Copy, Default)]
pub enum Kind {
    #[default]
    Invoke,
    Declare,
    DeployAccount,
    /// The destination is `sender`. The first calldata word is the L1 sender.
    L1Handler {
        selector: Felt,
        paid_fee_on_l1: u128,
    },
}
#[derive(Default)]
pub struct Transaction<'a> {
    pub kind: Kind,
    pub sender: Felt,
    pub nonce: Felt,
    pub class_hash: Felt,
    pub compiled_hash: Felt,
    pub salt: Felt,
    pub calldata: &'a [Felt],
    pub signature: &'a [Felt],
    pub paymaster: &'a [Felt],
    pub deployment: &'a [Felt],
    pub tip: u64,
    pub nonce_da: u64,
    pub fee_da: u64,
    pub bounds: Gas,
    pub prices: Prices,
}

#[repr(C)]
struct Input {
    kind: u64,
    version: u64,
    query: u64,
    sender: Felt,
    nonce: Felt,
    selector: Felt,
    class_hash: Felt,
    compiled: Felt,
    salt: Felt,
    max_fee: Felt,
    paid: Felt,
    calldata: *const Felt,
    signature: *const Felt,
    paymaster: *const Felt,
    deployment: *const Felt,
    facts: *const Felt,
    n: usize,
    nsig: usize,
    npay: usize,
    ndeploy: usize,
    nfacts: usize,
    tip: u64,
    nonce_da: u64,
    fee_da: u64,
    l1_only: u64,
    bounds: Gas,
    prices: Prices,
}

impl From<&Transaction<'_>> for Input {
    fn from(t: &Transaction<'_>) -> Self {
        let (kind, version, selector, paid) = match t.kind {
            Kind::Invoke => (1, 3, Felt::ZERO, Felt::ZERO),
            Kind::Declare => (2, 3, Felt::ZERO, Felt::ZERO),
            Kind::DeployAccount => (3, 3, Felt::ZERO, Felt::ZERO),
            Kind::L1Handler {
                selector,
                paid_fee_on_l1,
            } => (4, 0, selector, Felt::from(paid_fee_on_l1)),
        };
        Self {
            kind,
            version,
            query: 0,
            sender: t.sender,
            nonce: t.nonce,
            selector,
            class_hash: t.class_hash,
            compiled: t.compiled_hash,
            salt: t.salt,
            max_fee: 0.into(),
            paid,
            calldata: t.calldata.as_ptr(),
            signature: t.signature.as_ptr(),
            paymaster: t.paymaster.as_ptr(),
            deployment: t.deployment.as_ptr(),
            facts: ptr::null(),
            n: t.calldata.len(),
            nsig: t.signature.len(),
            npay: t.paymaster.len(),
            ndeploy: t.deployment.len(),
            nfacts: 0,
            tip: t.tip,
            nonce_da: t.nonce_da,
            fee_da: t.fee_da,
            l1_only: 0,
            bounds: t.bounds,
            prices: t.prices,
        }
    }
}

#[repr(C)]
#[derive(Default, Clone, Copy, Debug)]
pub struct Resources {
    pub steps: u64,
    pub holes: u64,
    pub blake: u64,
    pub builtins: [u64; 13],
}
/// The OS used to price compiled-class hashes. Include this in class-cache keys.
#[repr(i32)]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, Default)]
pub enum Pricing {
    #[default]
    Public = 0,
    Chained = 1,
}

/// Return the costs of a V2 class hash and a combined V1/V2 migration.
/// Pass an empty segment slice for a single unsegmented bytecode leaf.
pub fn casm_resources(
    words: &[Felt],
    entries: &[Entry],
    segments: &[usize],
) -> Option<(Resources, Resources)> {
    casm_resources_for(Pricing::Public, words, entries, segments)
}

/// Return the costs of a V2 class hash and a combined V1/V2 migration.
/// Pass an empty segment slice for a single unsegmented bytecode leaf.
pub fn casm_resources_for(
    pricing: Pricing,
    words: &[Felt],
    entries: &[Entry],
    segments: &[usize],
) -> Option<(Resources, Resources)> {
    let mut hash = Resources::default();
    let mut migration = Resources::default();
    let entries = class::entries(entries).ok()?;
    // SAFETY: The immutable input slices have their C layouts. Both outputs
    // are distinct writable Resources, and the estimator retains no pointers.
    let ok = unsafe {
        bf_casm_resources_for(
            pricing,
            words.as_ptr(),
            words.len(),
            entries.as_ptr(),
            entries.len(),
            segments.as_ptr(),
            segments.len(),
            &mut hash,
            &mut migration,
        )
    };
    (ok == 1).then_some((hash, migration))
}

#[derive(Clone, Copy)]
pub struct Resolved<'a> {
    pub class: &'a Class<'a>,
    pub compiled_hash: Felt,
    pub code_bytes: usize,
    pub sierra: bool,
    pub hash: Resources,
    pub migration: Option<(Felt, Resources)>,
}
#[repr(C)]
struct RawClass {
    image: *const c_void,
    compiled_hash: Felt,
    bytes: usize,
    sierra: i32,
    hash: Resources,
    migration: Resources,
    migrate: i32,
    v2: Felt,
}
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Key {
    Storage(Felt, Felt),
    Nonce(Felt),
    ClassHash(Felt),
    CompiledHash(Felt),
    Declared(Felt),
}
/// Return Some(0) for an absent state leaf. None marks a local fault.
/// Class labels and fees must come from the authenticated parent or the
/// verified declarations supplied with this candidate.
pub trait Parent<'a> {
    fn read(&self, key: Key) -> Option<Felt>;
    fn resolve(&self, hash: Felt) -> Option<Resolved<'a>>;
    /// Bytes of address space for a second worker, which runs a transaction again that
    /// needs more than the usual limits. It takes 5 to 11 GB for each depth of calls
    /// and is destroyed after that transaction. With zero such a block ends with
    /// [`Failure::Limit`], which is no verdict.
    fn large(&self) -> usize {
        0
    }
}

#[repr(C)]
#[derive(Clone, Copy, Default, Debug)]
pub struct Weights {
    pub l1_gas: u64,
    pub message_words: u64,
    pub events: u64,
    pub diff_size: u64,
    pub sierra_gas: u64,
    pub transactions: u64,
    pub proving_gas: u64,
    pub receipt_l2_gas: u64,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Config {
    pub capacity: Weights,
    pub instances: [u64; 13],
    pub blake_instances: u64,
}
impl Config {
    /// Gas attributed to a compiled class in the Sierra and proving totals.
    pub fn class_gas(&self, cost: &Resources) -> Option<(u64, u64)> {
        let (mut sierra, mut proving) = (0, 0);
        // SAFETY: Both repr(C) inputs are live and the outputs are distinct.
        let ok = unsafe { bf_class_gas(self, cost, &mut sierra, &mut proving) };
        (ok != 0).then_some((sierra, proving))
    }
}

impl Default for Config {
    fn default() -> Self {
        let mut config = Self {
            capacity: Weights::default(),
            instances: [0; 13],
            blake_instances: 0,
        };
        // SAFETY: A writable Config has the C BfBouncerConfig layout.
        unsafe { bf_bouncer_defaults(&mut config) };
        config
    }
}
#[repr(C)]
#[derive(Default)]
struct Summary {
    index: usize,
    weights: Weights,
    counts: [u64; 4],
    gas: Gas,
}

#[derive(Debug)]
pub struct Change {
    pub key: Key,
    pub before: Felt,
    pub after: Felt,
}
#[derive(Debug)]
pub struct Event {
    pub contract: Felt,
    pub call: usize,
    pub keys: Vec<Felt>,
    pub data: Vec<Felt>,
}
#[derive(Debug)]
pub struct Message {
    pub from: Felt,
    pub to: Felt,
    pub call: usize,
    pub payload: Vec<Felt>,
}
#[derive(Debug)]
pub struct Call {
    pub caller: Felt,
    pub contract: Felt,
    pub selector: Felt,
    pub class_hash: Felt,
    pub kind: u64,
    pub gas: u64,
    pub gas_left: u64,
    pub parent: Option<usize>,
    pub steps: usize,
    pub result: Vec<Felt>,
    pub phase: i32,
    pub failed: bool,
    pub delegate: bool,
    pub sierra: bool,
}
/// Resource inputs for protocol pricing. Execution excludes the fee transfer.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Usage {
    pub kind: i32,
    pub calldata: u64,
    pub signature: u64,
    pub code_bytes: u64,
    pub proof: u64,
    pub event_keys: u64,
    pub event_data: u64,
    pub messages: u64,
    pub payload_words: u64,
    pub modified_contracts: u64,
    pub storage_updates: u64,
    pub class_updates: u64,
    pub compiled_updates: u64,
    pub allocated: u64,
    pub sierra: u64,
    pub reverted_sierra: u64,
    pub reverted_steps: u64,
    pub vm: Resources,
}
#[derive(Debug)]
pub struct Receipt {
    pub reverted: bool,
    pub hash: Felt,
    pub fee: Felt,
    pub gas: Gas,
    pub da: Gas,
    pub usage: Usage,
    pub primitives: Resources,
    pub steps: usize,
    pub syscalls: usize,
    pub calls: Vec<Call>,
    pub events: Vec<Event>,
    pub messages: Vec<Message>,
}
/// Diagnostic for one ordered, paid revert. A missing spelling stays
/// absent. Never substitute an empty string in a receipt commitment.
#[derive(Debug, PartialEq, Eq)]
pub struct Revert {
    pub index: usize,
    pub text: Option<String>,
}

#[derive(Debug)]
pub struct CandidateReport {
    pub candidate: Candidate,
    /// Exactly one entry per reverted transaction, in transaction order.
    pub reverts: Vec<Revert>,
    pub stats: ParallelStats,
}

#[derive(Debug, Default)]
pub struct Candidate {
    pub receipts: Vec<Receipt>,
    pub diff: Vec<Change>,
    pub compressed: Vec<Change>,
    pub os_reads: Vec<(Key, Felt)>,
    /// When requested, first touches before finalization, including write-only
    /// cells and declaration markers. Only the ordered execution contributes.
    pub execution_reads: Option<Vec<(Key, Felt)>>,
    pub weights: Weights,
    pub gas: Gas,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Failure {
    Rejected,
    Full,
    Local,
    Limit,
    Vm,
    Unsupported,
    Invalid,
}
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Error {
    pub index: usize,
    pub reason: Failure,
}

#[repr(C)]
struct RawEvent {
    contract: Felt,
    call: usize,
    nk: usize,
    nd: usize,
    keys: *const Felt,
    data: *const Felt,
}
#[repr(C)]
struct RawMessage {
    from: Felt,
    to: Felt,
    call: usize,
    n: usize,
    payload: *const Felt,
}
#[repr(C)]
struct RawCall {
    caller: Felt,
    contract: Felt,
    selector: Felt,
    hash: Felt,
    kind: u64,
    gas: u64,
    left: u64,
    parent: usize,
    steps: usize,
    n: usize,
    result: *const Felt,
    phase: i32,
    failed: i32,
    delegate: i32,
    sierra: i32,
}
#[repr(C)]
struct RawReceipt {
    status: i32,
    phase: i32,
    fee_status: i32,
    vm_error: i32,
    hash: Felt,
    gas: Gas,
    da: Gas,
    fee: Felt,
    usage: Usage,
    steps: usize,
    syscalls: usize,
    nc: usize,
    ne: usize,
    nm: usize,
    calls: *const RawCall,
    events: *const RawEvent,
    messages: *const RawMessage,
    primitives: Resources,
    nvisited: usize,
    visited: *const c_void,
}

type Context = *mut c_void;
type Visit =
    unsafe extern "C" fn(Context, i32, *const Felt, *const Felt, *const Felt, *const Felt) -> i32;
#[repr(C)]
struct Host {
    read: unsafe extern "C" fn(Context, i32, *const Felt, *const Felt, *mut Felt) -> i32,
    resolve: unsafe extern "C" fn(Context, *const Felt, *mut RawClass) -> i32,
    receipt: unsafe extern "C" fn(Context, usize, *const RawReceipt),
    diff: Visit,
    compressed: Visit,
    os_reads: Visit,
    context: Context,
    large: usize,
}
const _: () = {
    assert!(size_of::<Input>() == 512 && size_of::<Block>() == 360 && size_of::<Config>() == 176);
    assert!(size_of::<RawClass>() == 352 && size_of::<RawReceipt>() == 600);
    assert!(
        size_of::<RawEvent>() == 72 && size_of::<RawMessage>() == 88 && size_of::<RawCall>() == 200
    );
    assert!(size_of::<Summary>() == 128 && size_of::<Host>() == 64);
};
#[repr(C)]
struct RawFailure {
    phase: i32,
    status: raw::CvmStatus,
    first_call: usize,
    detail: raw::CvmFailure,
    text: *const u8,
    length: usize,
}

extern "C" {
    fn bf_version_fault(block: *const Block, replay: i32, out: *mut c_char) -> *const c_char;
    fn bf_casm_resources_for(
        pricing: Pricing,
        words: *const Felt,
        count: usize,
        entries: *const raw::CvmEntry,
        nentries: usize,
        segments: *const usize,
        nsegments: usize,
        hash: *mut Resources,
        migration: *mut Resources,
    ) -> i32;
    fn bf_class_gas(
        config: *const Config,
        cost: *const Resources,
        sierra: *mut u64,
        proving: *mut u64,
    ) -> i32;
    fn bf_bouncer_defaults(config: *mut Config);
    fn bf_run_parallel_with_reverts(
        engine: *const raw::CvmEngine,
        host: *const Host,
        block: *const Block,
        old: *const Felt,
        config: *const Config,
        inputs: *const Input,
        n: usize,
        workers: usize,
        stats: *mut ParallelStats,
        revert: Option<unsafe extern "C" fn(Context, usize, *const RawFailure)>,
        out: *mut Summary,
    ) -> i32;
    fn bf_session_create(engine: *const raw::CvmEngine) -> *mut c_void;
    fn bf_session_destroy(session: *mut c_void);
    fn bf_session_run_capture(
        session: *mut c_void,
        host: *const Host,
        block: *const Block,
        old: *const Felt,
        config: *const Config,
        inputs: *const Input,
        n: usize,
        workers: usize,
        stats: *mut ParallelStats,
        revert: Option<unsafe extern "C" fn(Context, usize, *const RawFailure)>,
        capture: Option<Visit>,
        out: *mut Summary,
    ) -> i32;
}

struct Stage<'p, 'a> {
    parent: &'p dyn Parent<'a>,
    result: Candidate,
    reverts: Vec<Revert>,
    failed: bool,
}

// Context is a pointer to the live Stage in run(). The C executor is
// synchronous and never calls a second host callback before the first returns.
unsafe fn with_stage(
    ctx: Context,
    lookup: bool,
    f: impl FnOnce(&mut Stage<'_, '_>) -> Option<()>,
) -> i32 {
    let stage = unsafe { &mut *ctx.cast::<Stage<'_, '_>>() };
    if stage.failed {
        return 0;
    }
    match catch_unwind(AssertUnwindSafe(|| f(stage))) {
        Ok(Some(())) => 1,
        // A stale speculative lookup can fail on a key the ordered
        // execution never reaches. The executor adjudicates that miss.
        Ok(None) if lookup => 0,
        _ => {
            stage.failed = true;
            0
        }
    }
}
unsafe fn key(k: i32, a: *const Felt, p: *const Felt) -> Option<Key> {
    let a = unsafe { *a };
    Some(match k {
        0 => Key::Storage(a, unsafe { *p }),
        1 => Key::Nonce(a),
        2 => Key::ClassHash(a),
        3 => Key::CompiledHash(a),
        4 => Key::Declared(a),
        _ => return None,
    })
}
unsafe extern "C" fn read(
    ctx: Context,
    k: i32,
    a: *const Felt,
    p: *const Felt,
    out: *mut Felt,
) -> i32 {
    // SAFETY: The state reader passes live keys and one writable output.
    unsafe {
        with_stage(ctx, true, |s| {
            *out = s.parent.read(key(k, a, p)?)?;
            Some(())
        })
    }
}
unsafe extern "C" fn resolve(ctx: Context, hash: *const Felt, out: *mut RawClass) -> i32 {
    // SAFETY: The class lifetime covers the whole run and worker destruction.
    unsafe {
        with_stage(ctx, true, |s| {
            let c = s.parent.resolve(*hash)?;
            let (v2, migration) = c.migration.unwrap_or_default();
            *out = RawClass {
                image: c.class.pointer().cast(),
                compiled_hash: c.compiled_hash,
                bytes: c.code_bytes,
                sierra: c.sierra.into(),
                hash: c.hash,
                migration,
                migrate: c.migration.is_some().into(),
                v2,
            };
            Some(())
        })
    }
}
unsafe extern "C" fn visit<const K: usize>(
    ctx: Context,
    k: i32,
    a: *const Felt,
    p: *const Felt,
    before: *const Felt,
    after: *const Felt,
) -> i32 {
    // SAFETY: All values are callback-scoped and copied immediately.
    unsafe {
        with_stage(ctx, false, |s| {
            let c = Change {
                key: key(k, a, p)?,
                before: *before,
                after: *after,
            };
            match K {
                0 => s.result.diff.push(c),
                1 => s.result.compressed.push(c),
                2 => s.result.os_reads.push((c.key, c.before)),
                _ => s.result.execution_reads.as_mut()?.push((c.key, c.before)),
            }
            Some(())
        })
    }
}

unsafe fn slice<T>(_: &RawReceipt, p: *const T, n: usize) -> &[T] {
    if n == 0 {
        return &[];
    }
    // SAFETY: Pointer and count pairs come from the same checked C receipt.
    unsafe { std::slice::from_raw_parts(p, n) }
}

unsafe extern "C" fn receipt(ctx: Context, index: usize, raw: *const RawReceipt) {
    // SAFETY: No pointers into the worker arena escape this callback.
    unsafe {
        with_stage(ctx, false, |s| {
            let r = &*raw;
            if s.result.receipts.len() != index || !(0..=1).contains(&r.status) {
                return None;
            }
            let calls = slice(r, r.calls, r.nc)
                .iter()
                .map(|c| Call {
                    caller: c.caller,
                    contract: c.contract,
                    selector: c.selector,
                    class_hash: c.hash,
                    kind: c.kind,
                    gas: c.gas,
                    gas_left: c.left,
                    parent: (c.parent != usize::MAX).then_some(c.parent),
                    steps: c.steps,
                    result: slice(r, c.result, c.n).to_vec(),
                    phase: c.phase,
                    failed: c.failed != 0,
                    delegate: c.delegate != 0,
                    sierra: c.sierra != 0,
                })
                .collect();
            let events = slice(r, r.events, r.ne)
                .iter()
                .map(|e| Event {
                    contract: e.contract,
                    call: e.call,
                    keys: slice(r, e.keys, e.nk).to_vec(),
                    data: slice(r, e.data, e.nd).to_vec(),
                })
                .collect();
            let messages = slice(r, r.messages, r.nm)
                .iter()
                .map(|m| Message {
                    from: m.from,
                    to: m.to,
                    call: m.call,
                    payload: slice(r, m.payload, m.n).to_vec(),
                })
                .collect();
            s.result.receipts.push(Receipt {
                reverted: r.status == 1,
                hash: r.hash,
                fee: r.fee,
                gas: r.gas,
                da: r.da,
                usage: r.usage,
                primitives: r.primitives,
                steps: r.steps,
                syscalls: r.syscalls,
                calls,
                events,
                messages,
            });
            Some(())
        });
    }
}

unsafe extern "C" fn revert(ctx: Context, index: usize, failure: *const RawFailure) {
    // SAFETY: The ordered callback borrows this worker's diagnostic. Copy
    // its length-delimited bytes before the executor resets its buffer.
    unsafe {
        with_stage(ctx, false, |s| {
            if index + 1 != s.result.receipts.len() || !s.result.receipts[index].reverted {
                return None;
            }
            let text = match failure.as_ref() {
                Some(f) if !f.text.is_null() => {
                    let bytes = std::slice::from_raw_parts(f.text, f.length);
                    Some(std::str::from_utf8(bytes).ok()?.to_owned())
                }
                _ => None,
            };
            s.reverts.push(Revert { index, text });
            Some(())
        });
    }
}

/// Execute one complete V3 payload. Supply the old block hash from height
/// number minus ten. Only a complete, finalized candidate can be returned.
pub fn run<'a>(
    engine: &Engine,
    parent: &dyn Parent<'a>,
    block: &Block,
    old: Option<Felt>,
    config: &Config,
    txs: &[Transaction<'_>],
) -> Result<Candidate, Error> {
    execute::<false>(Backend::Fresh(engine), parent, block, old, config, txs, 1)
        .map(|r| r.candidate)
}

/// Like [`run`], including owned diagnostic text for reverted receipts.
pub fn run_with_reverts<'a>(
    engine: &Engine,
    parent: &dyn Parent<'a>,
    block: &Block,
    old: Option<Felt>,
    config: &Config,
    txs: &[Transaction<'_>],
) -> Result<CandidateReport, Error> {
    execute::<true>(Backend::Fresh(engine), parent, block, old, config, txs, 1)
}

#[derive(Clone, Copy, Default, Debug)]
#[repr(C)]
pub struct ParallelStats {
    pub workers: usize,
    pub retries: usize,
}

/// Speculate on a pinned snapshot. Host callbacks can occur on any worker,
/// including for transactions beyond a rejected prefix. They must return
/// deterministic results and leave the parent unchanged. Inputs, classes
/// and the engine are immutable until every worker has joined.
pub fn run_parallel<'a>(
    engine: &Engine,
    parent: &(dyn Parent<'a> + Sync),
    block: &Block,
    old: Option<Felt>,
    config: &Config,
    txs: &[Transaction<'_>],
    workers: usize,
) -> Result<(Candidate, ParallelStats), Error> {
    execute::<false>(
        Backend::Fresh(engine),
        parent,
        block,
        old,
        config,
        txs,
        workers,
    )
    .map(|r| (r.candidate, r.stats))
}

/// Like [`run_parallel`], including diagnostics from ordered attempts only.
pub fn run_parallel_with_reverts<'a>(
    engine: &Engine,
    parent: &(dyn Parent<'a> + Sync),
    block: &Block,
    old: Option<Felt>,
    config: &Config,
    txs: &[Transaction<'_>],
    workers: usize,
) -> Result<CandidateReport, Error> {
    execute::<true>(
        Backend::Fresh(engine),
        parent,
        block,
        old,
        config,
        txs,
        workers,
    )
}

/// Reuse Cairo VM allocations across candidates without retaining any parent
/// state. Calling run requires exclusive access. Drop to release all workers.
pub struct Session<'e> {
    engine: &'e Engine,
    raw: ptr::NonNull<c_void>,
    capture: bool,
}

impl<'e> Session<'e> {
    pub fn new(engine: &'e Engine) -> Option<Self> {
        // SAFETY: The returned session cannot outlive its immutable engine.
        let raw = ptr::NonNull::new(unsafe { bf_session_create(engine.pointer()) })?;
        Some(Self {
            engine,
            raw,
            capture: false,
        })
    }

    /// Record raw execution reads in subsequent successful candidates.
    /// Off by default. Does not affect finalized OS reads.
    pub fn capture_execution_reads(&mut self, enabled: bool) {
        self.capture = enabled;
    }

    pub fn engine(&self) -> &'e Engine {
        self.engine
    }

    pub fn run<'a>(
        &mut self,
        parent: &(dyn Parent<'a> + Sync),
        block: &Block,
        old: Option<Felt>,
        config: &Config,
        txs: &[Transaction<'_>],
        workers: usize,
    ) -> Result<CandidateReport, Error> {
        execute::<true>(
            Backend::Warm(self),
            parent,
            block,
            old,
            config,
            txs,
            workers,
        )
    }
}

impl Drop for Session<'_> {
    fn drop(&mut self) {
        // SAFETY: The owner is unique. All calls are synchronous.
        unsafe { bf_session_destroy(self.raw.as_ptr()) }
    }
}

enum Backend<'a, 'e> {
    Fresh(&'e Engine),
    Warm(&'a mut Session<'e>),
}

fn execute<'a, const CAPTURE: bool>(
    backend: Backend<'_, '_>,
    parent: &dyn Parent<'a>,
    block: &Block,
    old: Option<Felt>,
    config: &Config,
    txs: &[Transaction<'_>],
    workers: usize,
) -> Result<CandidateReport, Error> {
    let inputs: Vec<_> = txs.iter().map(Input::from).collect();
    let mut stage = Stage {
        parent,
        result: Candidate::default(),
        reverts: Vec::new(),
        failed: false,
    };
    if matches!(&backend, Backend::Warm(s) if s.capture) {
        stage.result.execution_reads = Some(Vec::new());
    }
    let host = Host {
        read,
        resolve,
        receipt,
        diff: visit::<0>,
        compressed: visit::<1>,
        os_reads: visit::<2>,
        context: ptr::addr_of_mut!(stage).cast(),
        large: parent.large(),
    };
    let mut summary = Summary::default();
    let mut stats = ParallelStats::default();
    // SAFETY: All inputs borrow live slices. The engine, class registry,
    // callbacks, context and summary outlive this synchronous C invocation.
    let rc = unsafe {
        // C serializes every callback, joins all workers before returning,
        // and invokes a non-Sync Parent only on the caller (workers == 1).
        match backend {
            Backend::Fresh(engine) => bf_run_parallel_with_reverts(
                engine.pointer(),
                &host,
                block,
                old.as_ref().map_or(ptr::null(), ptr::from_ref),
                config,
                inputs.as_ptr(),
                inputs.len(),
                workers,
                &mut stats,
                if CAPTURE { Some(revert) } else { None },
                &mut summary,
            ),
            Backend::Warm(session) => bf_session_run_capture(
                session.raw.as_ptr(),
                &host,
                block,
                old.as_ref().map_or(ptr::null(), ptr::from_ref),
                config,
                inputs.as_ptr(),
                inputs.len(),
                workers,
                &mut stats,
                if CAPTURE { Some(revert) } else { None },
                if session.capture {
                    Some(visit::<3>)
                } else {
                    None
                },
                &mut summary,
            ),
        }
    };
    if rc != 0 || stage.failed {
        return Err(Error {
            index: summary.index,
            reason: if stage.failed {
                Failure::Local
            } else {
                match rc {
                    2 => Failure::Rejected,
                    3 => Failure::Full,
                    4 => Failure::Local,
                    5 => Failure::Limit,
                    6 => Failure::Vm,
                    7 => Failure::Unsupported,
                    _ => Failure::Invalid,
                }
            },
        });
    }
    stage.result.weights = summary.weights;
    stage.result.gas = summary.gas;
    Ok(CandidateReport {
        candidate: stage.result,
        reverts: stage.reverts,
        stats,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn versions_by_name() {
        for name in ["0.14.4", "0.14.5"] {
            assert!(Version::new(name).is_ok());
        }
        for (name, wanted) in [
            (
                "0.14.6",
                "blockifier-c has no rules for new blocks of Starknet 0.14.6",
            ),
            (
                "0.14.3",
                "blockifier-c has no rules for new blocks of Starknet 0.14.3",
            ),
            (
                "0.14.4\0",
                "blockifier-c has no rules for new blocks of Starknet 0.14.4?",
            ),
            (
                "0.14.4.0000000000000",
                "blockifier-c has no rules for new blocks of Starknet 0.14.4.000000000...",
            ),
            (
                "",
                "blockifier-c needs the Starknet version of the block, and it is empty",
            ),
        ] {
            assert_eq!(Version::new(name).err().unwrap().to_string(), wanted);
        }
    }

    struct Snapshot<'a> {
        class: &'a Class<'a>,
        fail: bool,
    }

    impl<'a> Parent<'a> for Snapshot<'a> {
        fn read(&self, key: Key) -> Option<Felt> {
            if self.fail {
                return None;
            }
            Some(match key {
                Key::ClassHash(a) if a == 42.into() || a == 43.into() => 101.into(),
                Key::Storage(token, _) if token == 43.into() => 1000000000.into(),
                _ => 0.into(),
            })
        }
        fn resolve(&self, hash: Felt) -> Option<Resolved<'a>> {
            (hash == 101.into()).then_some(Resolved {
                class: self.class,
                compiled_hash: if self.class.is_legacy() {
                    Felt::ZERO
                } else {
                    1.into()
                },
                code_bytes: 224,
                sierra: !self.class.is_legacy(),
                hash: Resources {
                    steps: 100,
                    ..Default::default()
                },
                migration: None,
            })
        }
    }

    #[cfg(feature = "casm")]
    #[test]
    fn cairo_zero_error_message_at_pc_or_caller_prevents_invented_revert_text() {
        use serde_json::json;
        let engine = Engine::new().unwrap();
        let mut class = json!({
            "program": {
                "prime": "0x800000000000011000000000000000000000000000000000000000000000001",
                "hints": {}, "builtins": [],
                "data": [
                    // Execute calls pc 3. At pc 7 the assertion 3 == 5 fails.
                    "0x1104800180018000", "0x3", "0x208b7fff7fff7ffe",
                    "0x480680017fff8000", "0x0", "0x480680017fff8000", "0x3",
                    "0x400680017fff7fff", "0x5", "0x208b7fff7fff7ffe",
                    // Validation and fee transfer return successfully.
                    "0x480280007ffb8000", "0x480680017fff8000", "0x0",
                    "0x480a7ffd7fff8000", "0x208b7fff7fff7ffe"
                ]
            },
            "entry_points_by_type": {"EXTERNAL": [
                {"offset": 0, "selector": Felt::selector("__execute__").to_string()},
                {"offset": 10, "selector": Felt::selector("__validate__").to_string()},
                {"offset": 10, "selector": Felt::selector("transfer").to_string()}
            ]}
        });
        let prices = Prices {
            l1: 1.into(),
            l2: 1.into(),
            data: 1.into(),
        };
        let block = Block {
            number: 10,
            strk: 43.into(),
            strk_prices: prices,
            blob: 1,
            version: Version::new("0.14.4").unwrap(),
            ..Default::default()
        };
        let tx = Transaction {
            sender: 42.into(),
            prices,
            bounds: Gas {
                l1: 100000,
                l2: 100000000,
                data: 100000,
            },
            ..Default::default()
        };
        for (start, end, covered) in [(5, 7, false), (7, 8, true), (0, 1, true), (8, 15, false)] {
            class["program"]["attributes"] = json!([
                {"name": "other", "start_pc": 0, "end_pc": 15},
                {"name": "error_message", "start_pc": 1, "end_pc": 4, "value": "unused"},
                {"name": "error_message", "start_pc": start, "end_pc": end, "value": "custom"}
            ]);
            let (image, _, _) = legacy::compile_with_costs(&engine, &class).unwrap();
            let parent = Snapshot {
                class: &image,
                fail: false,
            };
            let report = run_with_reverts(
                &engine,
                &parent,
                &block,
                Some(88.into()),
                &Config::default(),
                std::slice::from_ref(&tx),
            )
            .unwrap();
            assert!(report.candidate.receipts[0].reverted);
            assert_eq!(report.reverts.len(), 1);
            let text = &report.reverts[0].text;
            assert_eq!(text.is_none(), covered);
            if let Some(s) = text {
                assert!(s.contains("3 != 5"), "{s}");
            }
        }
    }

    #[test]
    fn finalized_candidate_and_rejected_suffix() {
        let engine = Engine::new().unwrap();
        // Echo the calldata as return data. A single VALID word passes
        // validation. This tests ownership across subsequent worker resets.
        let code = [
            0x480a7ffa7fff8000_u64,
            0x480a7ffb7fff8000,
            0x480680017fff8000,
            0,
            0x480a7ffc7fff8000,
            0x480a7ffd7fff8000,
            0x208b7fff7fff7ffe,
        ]
        .map(Felt::from);
        let entries = ["__validate__", "__execute__", "transfer"].map(|name| Entry {
            kind: EntryKind::External,
            selector: Felt::selector(name),
            pc: 0,
            builtins: Vec::new(),
        });
        let class = engine.compile(&code, &[], &entries).unwrap();
        let mut parent = Snapshot {
            class: &class,
            fail: false,
        };
        let prices = Prices {
            l1: 1.into(),
            l2: 1.into(),
            data: 1.into(),
        };
        let block = Block {
            number: 10,
            strk: 43.into(),
            strk_prices: prices,
            blob: 1,
            version: Version::new("0.14.4").unwrap(),
            ..Default::default()
        };
        let calldata = [0x56414c4944u64.into()];
        let tx = |n: u64| Transaction {
            sender: 42.into(),
            nonce: n.into(),
            calldata: &calldata,
            prices,
            bounds: Gas {
                l1: 100000,
                l2: 100000000,
                data: 100000,
            },
            ..Default::default()
        };
        let config = Config::default();
        let execute = |p: &Snapshot<'_>, txs: &[Transaction<'_>]| {
            run(&engine, p, &block, Some(88.into()), &config, txs)
        };
        assert_eq!(
            execute(&parent, &[tx(0), tx(0)]).unwrap_err(),
            Error {
                index: 1,
                reason: Failure::Rejected
            }
        );
        let candidate = execute(&parent, &[tx(0), tx(1)]).unwrap();
        assert_eq!(candidate.weights.transactions, 2);
        assert_eq!(candidate.receipts.len(), 2);
        assert_eq!(candidate.receipts[0].calls[0].result, calldata);
        assert_ne!(candidate.receipts[0].hash, candidate.receipts[1].hash);
        assert_eq!(
            candidate.receipts[1].calls[2].result[1],
            candidate.receipts[1].fee
        );
        assert!(candidate
            .diff
            .iter()
            .any(|c| c.key == Key::Nonce(42.into()) && c.after == 2.into()));
        assert!(candidate
            .diff
            .iter()
            .any(|c| c.key == Key::Storage(1.into(), 0.into()) && c.after == 88.into()));
        assert!(!candidate.compressed.is_empty() && !candidate.os_reads.is_empty());
        assert!(candidate.execution_reads.is_none());
        let mut warm = Session::new(&engine).unwrap();
        warm.capture_execution_reads(true);
        assert!(warm
            .run(
                &parent,
                &block,
                Some(88.into()),
                &config,
                &[tx(0), tx(0)],
                2
            )
            .is_err());
        let captured = warm
            .run(
                &parent,
                &block,
                Some(88.into()),
                &config,
                &[tx(0), tx(1)],
                2,
            )
            .unwrap()
            .candidate;
        let raw = captured.execution_reads.unwrap();
        assert!(raw.contains(&(Key::Nonce(42.into()), Felt::ZERO)));
        assert!(raw.contains(&(Key::Storage(1.into(), 0.into()), Felt::ZERO)));
        assert!(!raw
            .iter()
            .any(|(k, _)| matches!(k, Key::Storage(a,_) if *a == 2.into())));
        assert_eq!(candidate.os_reads, captured.os_reads);
        warm.capture_execution_reads(false);
        assert!(warm
            .run(&parent, &block, Some(88.into()), &config, &[], 1)
            .unwrap()
            .candidate
            .execution_reads
            .is_none());
        // Keep validation and transfer successful, but put the panic
        // flag on the second copy used for execution. The report must
        // survive the next transaction and destruction of the worker.
        let mut failing = code.to_vec();
        failing.extend_from_slice(&code);
        failing[code.len() + 3] = 1.into();
        let mut entries = entries;
        entries[1].pc = code.len() as u64;
        let class = engine.compile(&failing, &[], &entries).unwrap();
        let panics = Snapshot {
            class: &class,
            fail: false,
        };
        let report = run_with_reverts(
            &engine,
            &panics,
            &block,
            Some(88.into()),
            &config,
            &[tx(0), tx(1)],
        )
        .unwrap();
        assert_eq!(report.reverts.len(), 2);
        for (i, revert) in report.reverts.iter().enumerate() {
            assert_eq!(revert.index, i);
            assert!(report.candidate.receipts[i].reverted);
            assert!(revert.text.as_ref().unwrap().contains("VALID"));
        }
        assert_eq!(
            run_with_reverts(
                &engine,
                &panics,
                &block,
                Some(88.into()),
                &config,
                &[tx(0), tx(0)]
            )
            .unwrap_err()
            .index,
            1
        );
        parent.fail = true;
        assert_eq!(
            execute(&parent, &[tx(0)]).unwrap_err().reason,
            Failure::Local
        );
    }
}
