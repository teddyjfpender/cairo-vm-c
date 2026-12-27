use crate::{raw, Class, Engine, Felt};
use std::ffi::{c_int, c_void};
use std::{
    any::Any,
    borrow::Cow,
    error, fmt,
    panic::{catch_unwind, AssertUnwindSafe},
    slice,
};

/// Your state, as contracts ask for it.
///
/// The library asks only what it cannot know, and only about the state before the
/// call: it remembers each answer, and writes and undoes changes itself. It asks at
/// most once per slot, contract, class and block number.
///
/// Implement the questions that your contracts can ask. A contract that asks
/// another one gets no verdict ([`crate::Error::Unsupported`]), and the error names
/// the method. `()` is a host that answers nothing.
///
/// A panic in a method stops the call, and [`crate::Worker::call`] raises it again.
/// The worker can be used after that.
pub trait Host {
    /// The value of a storage slot. Zero if it was never written.
    fn storage(&mut self, contract: Felt, key: Felt) -> Result<Felt, Stop> {
        let _ = (contract, key);
        Err(Stop::NotAnswered)
    }

    /// The class of a contract. Zero if nothing is deployed there.
    fn class_hash(&mut self, contract: Felt) -> Result<Felt, Stop> {
        let _ = contract;
        Err(Stop::NotAnswered)
    }

    /// The code of a class. `None` if it was never declared, which ends the
    /// transaction. For a Cairo 0 class, or one that did not load, answer
    /// [`Stop::Cannot`].
    fn class_code(&mut self, class_hash: Felt) -> Result<Option<Code>, Stop> {
        let _ = class_hash;
        Err(Stop::NotAnswered)
    }

    /// The hash of an old block. [`crate::Rules::block_hash_lag`] was checked.
    fn block_hash(&mut self, number: u64) -> Result<Felt, Stop> {
        let _ = number;
        Err(Stop::NotAnswered)
    }

    /// The address of a new contract: [`Deploy::address`], or a rule of your own.
    fn deploy_address(&mut self, deploy: &Deploy<'_>) -> Result<Felt, Stop> {
        let _ = deploy;
        Err(Stop::NotAnswered)
    }

    /// The hash of the version 0 transaction that the syscall MetaTxV0 pretends to
    /// be.
    fn meta_tx(&mut self, meta: &MetaTx<'_>) -> Result<Felt, Stop> {
        let _ = meta;
        Err(Stop::NotAnswered)
    }

    /// Curve arithmetic. `None` if [`SecpOp::New`] or [`SecpOp::FromX`] names no
    /// point.
    fn secp(&mut self, curve: Curve, op: SecpOp) -> Result<Option<SecpPoint>, Stop> {
        let _ = (curve, op);
        Err(Stop::NotAnswered)
    }
}

/// Answers nothing: for contracts that compute and ask nobody.
impl Host for () {}

/// Why a host does not answer. `?` turns any error of yours into [`Stop::Failed`].
#[derive(Debug)]
pub enum Stop {
    /// This host has no such answer. What the methods of [`Host`] say by default.
    NotAnswered,
    /// The library must not decide this call: run it on your other VM. The text
    /// says why.
    Cannot(Cow<'static, str>),
    /// Your own state could not be read.
    Failed(Box<dyn error::Error + Send + Sync>),
}

impl<E: error::Error + Send + Sync + 'static> From<E> for Stop {
    fn from(error: E) -> Stop {
        Stop::Failed(Box::new(error))
    }
}

/// How gas is counted for a class. The CASM file does not say it.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Metering {
    /// The Sierra gas counter: classes of Sierra version 1.7.0 and later.
    Gas = raw::CVM_BY_GAS as isize,
    /// Cairo steps: older classes, and all that they call.
    Steps = raw::CVM_BY_STEPS as isize,
}

/// What Starknet shows a few old account classes instead of the transaction as it
/// is, if that has version 3. The constants of a protocol version list them.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Shown {
    /// Version 1, with the bounds of version 3. Only up to the tip that the
    /// constants name.
    pub version_1: bool,
    /// Only the first two bounds, without L1 data gas.
    pub two_bounds: bool,
}

impl Shown {
    /// As it is: what every other class sees.
    pub const AS_IT_IS: Shown = Shown {
        version_1: false,
        two_bounds: false,
    };
}

/// A class and how to run it.
#[derive(Clone, Debug)]
pub struct Code {
    pub class: Class,
    pub metering: Metering,
    pub shown: Shown,
}

impl Code {
    pub(crate) fn raw(&self) -> raw::CvmCode {
        let flag = |on, flag| if on { flag } else { 0 };
        raw::CvmCode {
            image: self.class.pointer(),
            metering: self.metering as u64,
            shown: flag(self.shown.version_1, raw::CVM_SHOW_VERSION_1)
                | flag(self.shown.two_bounds, raw::CVM_SHOW_TWO_BOUNDS),
        }
    }
}

/// A contract that wants to exist.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Deploy<'a> {
    /// Zero for `deploy_from_zero`.
    pub deployer: Felt,
    pub class_hash: Felt,
    pub salt: Felt,
    pub args: &'a [Felt],
}

impl Deploy<'_> {
    /// Starknet's formula for the address.
    pub fn address(&self) -> Felt {
        let deploy = raw::CvmDeploy {
            deployer: self.deployer.raw(),
            class_hash: self.class_hash.raw(),
            salt: self.salt.raw(),
            args: Felt::pointer(self.args),
            count: self.args.len(),
        };
        let mut out = raw::Felt::default();
        // SAFETY: a whole struct with a list and its length, and room for the
        // answer. It fails only for numbers that are no felts.
        let done = unsafe { raw::cvm_deploy_address(std::ptr::null_mut(), &deploy, &mut out) };
        debug_assert_eq!(done, raw::CVM_HOST_OK);
        Felt::wrap(out)
    }
}

/// The version 0 invoke that MetaTxV0 pretends to be. Its nonce and its highest fee
/// are zero.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct MetaTx<'a> {
    pub contract: Felt,
    pub selector: Felt,
    pub args: &'a [Felt],
    pub signature: &'a [Felt],
    /// Its version is 0, or 2^128 if this is true.
    pub simulation: bool,
    pub chain_id: Felt,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Curve {
    Secp256k1,
    Secp256r1,
}

/// Four limbs of 64 bits, the least significant first.
pub type U256 = [u64; 4];

/// A point in affine coordinates. (0, 0) is infinity.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct SecpPoint {
    pub x: U256,
    pub y: U256,
}

/// Coordinates are below the field prime. The points of `Add` and `Mul` are some
/// that you returned earlier in this call, or infinity.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SecpOp {
    /// Is this a point of the curve?
    New(SecpPoint),
    /// The point with this x whose y is odd, or even.
    FromX {
        x: U256,
        odd: bool,
    },
    Add(SecpPoint, SecpPoint),
    /// Any scalar: reduce it by the order of the curve.
    Mul(SecpPoint, U256),
}

/* ---- Crossing to C ------------------------------------------------------- */

/// What the callbacks of one call share.
pub(crate) struct Bridge<'a, H: ?Sized> {
    pub host: &'a mut H,
    pub engine: &'a Engine,
    /// Handles to the classes that the host gave: C uses them until the call ends.
    pub classes: Vec<Class>,
    pub thrown: Option<Thrown>,
}

/// Why a callback did not answer, kept until the call has returned.
pub(crate) enum Thrown {
    Panic(Box<dyn Any + Send>),
    Stop(Stop),
}

impl<H: Host + ?Sized> Bridge<'_, H> {
    pub(crate) fn callbacks(&mut self) -> raw::CvmCallbacks {
        raw::CvmCallbacks {
            context: std::ptr::from_mut(self).cast(),
            storage: Some(storage::<H>),
            class_hash: Some(class_hash::<H>),
            class_code: Some(class_code::<H>),
            block_hash: Some(block_hash::<H>),
            deploy_address: Some(deploy_address::<H>),
            meta_tx: Some(meta_tx::<H>),
            secp: Some(secp::<H>),
            witness: None,
        }
    }
}

/// Ask the host and keep what goes wrong. A panic must not reach the C code, which
/// has no way to unwind: a callback of type `extern "C"` would abort the program.
///
/// SAFETY: `context` is the bridge of the running call. The library runs one
/// callback at a time and only during `cvm_worker_call`, so nobody else has it.
unsafe fn ask<H: Host + ?Sized, T>(
    context: *mut c_void,
    question: impl FnOnce(&mut H) -> Result<T, Stop>,
    answer: impl FnOnce(&mut Bridge<'_, H>, T) -> c_int,
) -> c_int {
    // SAFETY: see above.
    let bridge = unsafe { &mut *context.cast::<Bridge<'_, H>>() };
    // Unwind safety: the host is the caller's, who gets the panic too.
    let (thrown, code) = match catch_unwind(AssertUnwindSafe(|| question(bridge.host))) {
        Ok(Ok(x)) => return answer(bridge, x),
        Ok(Err(stop @ Stop::Failed(_))) => (Thrown::Stop(stop), raw::CVM_HOST_FAIL),
        Ok(Err(stop)) => (Thrown::Stop(stop), raw::CVM_HOST_CANNOT),
        Err(panic) => (Thrown::Panic(panic), raw::CVM_HOST_FAIL),
    };
    bridge.thrown = Some(thrown);
    code
}

/// SAFETY for all callbacks below: C passes the context of `Bridge::callbacks`,
/// pointers to whole felts and structs, lists with their lengths, and room for the
/// answer. All of them live until the callback returns.
unsafe fn read(x: *const raw::Felt) -> Felt {
    Felt::wrap(unsafe { *x })
}

/// SAFETY: `count` felts at `list`, which may be NULL if there are none.
pub(crate) unsafe fn list<'a>(list: *const raw::Felt, count: usize) -> &'a [Felt] {
    if count == 0 {
        return &[];
    }
    // SAFETY: see above. The layout is the same, and all felts of the library are
    // below the prime.
    unsafe { slice::from_raw_parts(list.cast(), count) }
}

unsafe extern "C" fn storage<H: Host + ?Sized>(
    context: *mut c_void,
    contract: *const raw::Felt,
    key: *const raw::Felt,
    value: *mut raw::Felt,
) -> c_int {
    unsafe {
        let (contract, key) = (read(contract), read(key));
        ask::<H, _>(context, |h| h.storage(contract, key), |_, x| put(value, x))
    }
}

/// SAFETY: room for a felt.
unsafe fn put(out: *mut raw::Felt, x: Felt) -> c_int {
    unsafe { *out = x.raw() };
    raw::CVM_HOST_OK
}

unsafe extern "C" fn class_hash<H: Host + ?Sized>(
    context: *mut c_void,
    contract: *const raw::Felt,
    out: *mut raw::Felt,
) -> c_int {
    unsafe {
        let contract = read(contract);
        ask::<H, _>(context, |h| h.class_hash(contract), |_, x| put(out, x))
    }
}

unsafe extern "C" fn class_code<H: Host + ?Sized>(
    context: *mut c_void,
    class_hash: *const raw::Felt,
    out: *mut raw::CvmCode,
) -> c_int {
    unsafe {
        let class_hash = read(class_hash);
        ask::<H, _>(
            context,
            |h| h.class_code(class_hash),
            |bridge, code| {
                let Some(code) = code else {
                    return raw::CVM_HOST_NONE;
                };
                if !code.class.engine().same(bridge.engine) {
                    let text = "the class was compiled with another Engine than the worker's";
                    bridge.thrown = Some(Thrown::Stop(Stop::Failed(text.into())));
                    return raw::CVM_HOST_FAIL;
                }
                *out = code.raw();
                bridge.classes.push(code.class);
                raw::CVM_HOST_OK
            },
        )
    }
}

unsafe extern "C" fn block_hash<H: Host + ?Sized>(
    context: *mut c_void,
    number: u64,
    out: *mut raw::Felt,
) -> c_int {
    unsafe { ask::<H, _>(context, |h| h.block_hash(number), |_, x| put(out, x)) }
}

unsafe extern "C" fn deploy_address<H: Host + ?Sized>(
    context: *mut c_void,
    deploy: *const raw::CvmDeploy,
    out: *mut raw::Felt,
) -> c_int {
    unsafe {
        let d = &*deploy;
        let deploy = Deploy {
            deployer: Felt::wrap(d.deployer),
            class_hash: Felt::wrap(d.class_hash),
            salt: Felt::wrap(d.salt),
            args: list(d.args, d.count),
        };
        ask::<H, _>(context, |h| h.deploy_address(&deploy), |_, x| put(out, x))
    }
}

unsafe extern "C" fn meta_tx<H: Host + ?Sized>(
    context: *mut c_void,
    meta: *const raw::CvmMetaTx,
    info: *mut raw::CvmTxInfo,
) -> c_int {
    unsafe {
        let m = &*meta;
        let meta = MetaTx {
            contract: Felt::wrap(m.contract),
            selector: Felt::wrap(m.selector),
            args: list(m.args, m.count),
            signature: list(m.signature, m.signature_count),
            simulation: (*info).version.limb[2] != 0,
            chain_id: Felt::wrap((*info).chain_id),
        };
        ask::<H, _>(
            context,
            |h| h.meta_tx(&meta),
            |_, x| put(&raw mut (*info).hash, x),
        )
    }
}

fn point(p: raw::CvmSecpPoint) -> SecpPoint {
    SecpPoint {
        x: p.x.limb,
        y: p.y.limb,
    }
}

unsafe extern "C" fn secp<H: Host + ?Sized>(
    context: *mut c_void,
    secp: *const raw::CvmSecp,
    out: *mut raw::CvmSecpPoint,
) -> c_int {
    unsafe {
        let s = &*secp;
        let curve = match s.curve {
            raw::CVM_SECP256K1 => Curve::Secp256k1,
            _ => Curve::Secp256r1,
        };
        let op = match s.op {
            raw::CVM_SECP_NEW => SecpOp::New(point(s.a)),
            raw::CVM_SECP_FROM_X => SecpOp::FromX {
                x: s.a.x.limb,
                odd: s.odd != 0,
            },
            raw::CVM_SECP_ADD => SecpOp::Add(point(s.a), point(s.b)),
            _ => SecpOp::Mul(point(s.a), s.scalar.limb),
        };
        ask::<H, _>(
            context,
            |h| h.secp(curve, op),
            |_, p| {
                let Some(p) = p else {
                    return raw::CVM_HOST_NONE;
                };
                *out = raw::CvmSecpPoint {
                    x: raw::CvmU256 { limb: p.x },
                    y: raw::CvmU256 { limb: p.y },
                };
                raw::CVM_HOST_OK
            },
        )
    }
}

impl fmt::Display for Curve {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Curve::Secp256k1 => "secp256k1",
            Curve::Secp256r1 => "secp256r1",
        })
    }
}
