//! The C interface, include/engine.h, name for name. That header explains every
//! item. The rest of this crate is built on it: come here only for what the rest
//! does not have, which is the memory of a finished call (`witness`).
//!
//! Everything here is unsafe to call. What a receipt points to belongs to the
//! worker until its next call. No panic may leave a callback: catch it, return
//! [`CVM_HOST_FAIL`], and raise it again after [`cvm_worker_call`].
//!
//! Enums are plain integers here, so that an unexpected value from C is never
//! an invalid Rust value. Only structs that may be all zero have a `Default`.
//! The others are what you have to say about a call: write every field, and the
//! compiler finds the one that you forgot.
#![allow(non_camel_case_types, missing_debug_implementations)]
use std::ffi::{c_char, c_int, c_long, c_void};

/// Opaque: only pointers to them exist.
#[derive(Debug)]
#[repr(C)]
pub struct Cvm([u8; 0]);
#[derive(Debug)]
#[repr(C)]
pub struct CvmEngine([u8; 0]);
#[derive(Debug)]
#[repr(C)]
pub struct CvmClass([u8; 0]);
#[derive(Debug)]
#[repr(C)]
pub struct CvmWorker([u8; 0]);

/// Name, size and (field, offset) of each struct, for the layout test.
pub type Layout = (&'static str, usize, &'static [(&'static str, usize)]);

macro_rules! structs {
    ($($(#[$meta:meta])* pub struct $name:ident { $($(#[$about:meta])* $field:ident: $ty:ty,)* })*) => {
        $(
            $(#[$meta])*
            #[repr(C)]
            #[derive(Clone, Copy, Debug)]
            pub struct $name { $($(#[$about])* pub $field: $ty,)* }
        )*
        pub const LAYOUTS: &[Layout] = &[$((
            stringify!($name),
            size_of::<$name>(),
            &[$((stringify!($field), std::mem::offset_of!($name, $field)),)*],
        ),)*];
    };
}

macro_rules! may_be_zero {
    ($($name:ident,)*) => {
        $(impl Default for $name {
            fn default() -> Self {
                // SAFETY: integers, raw pointers, optional functions and
                // arrays of them. All zero is a valid value of each.
                unsafe { std::mem::zeroed() }
            }
        })*
    };
}

/// Does not compile if one of these structs has a `Default`: two impls would fit
/// the last line then. With one, `..Default::default()` could hide a field that
/// the caller forgot.
macro_rules! must_be_filled {
    ($($name:ident,)*) => {
        $(const _: fn() = || {
            struct HasDefault;
            trait Fits<T> {
                fn check() {}
            }
            impl<T> Fits<()> for T {}
            impl<T: Default> Fits<HasDefault> for T {}
            <$name as Fits<_>>::check()
        };)*
    };
}

macro_rules! constants {
    ($($name:ident: $ty:ty = $value:expr,)*) => {
        $(pub const $name: $ty = $value;)*
        /// Every constant above with its value, for the layout test.
        pub const CONSTANTS: &[(&str, u64)] = &[$((stringify!($name), $name as u64),)*];
    };
}

// One constant for each kind of hint and `HINT_KINDS`, all of them with their
// names. build.rs reads them from include/hint.def.
include!(concat!(env!("OUT_DIR"), "/hint_kinds.rs"));

pub type CvmError = c_int;
pub type CvmBuiltin = c_int;
pub type CvmExprKind = c_int;
pub type CvmHintKind = c_int;
pub type CvmLegacyKind = c_int;
pub type CvmStatus = c_int;
pub type CvmReason = c_int;
pub type CvmFaultKind = c_int;

structs! {
    /// A felt below the field prime, least significant limb first.
    pub struct Felt {
        limb: [u64; 4],
    }
    pub struct CvmAddr {
        seg: c_long,
        off: u64,
    }
    pub struct CvmRegs {
        pc: CvmAddr,
        ap: u64,
        fp: u64,
    }
    pub struct CvmRef {
        fp: c_int,
        offset: c_int,
    }
    pub struct CvmExpr {
        kind: CvmExprKind,
        a: CvmRef,
        b: CvmRef,
        imm: Felt,
    }
    pub struct CvmLegacyHint {
        pc: usize,
        kind: CvmLegacyKind,
        refs: [CvmExpr; 4],
    }
    pub struct CvmLegacyMessage {
        start: usize,
        end: usize,
    }
    pub struct CvmHint {
        pc: usize,
        kind: CvmHintKind,
        args: [CvmExpr; 6],
        out: [CvmRef; 6],
    }
    pub struct CvmHintInfo {
        name: *const c_char,
        inputs: *const c_char,
        outputs: *const c_char,
        kind: CvmHintKind,
        refused: *const c_char,
    }
    pub struct CvmClassError {
        what: *const c_char,
        index: usize,
        pc: u64,
        name: *const c_char,
        reason: *const c_char,
    }
    pub struct CvmEntry {
        selector: Felt,
        kind: u64,
        pc: u64,
        count: u64,
        builtins: [CvmBuiltin; CVM_ENTRY_BUILTINS],
    }
    pub struct CvmPrice {
        base: u64,
        item: u64,
    }
    /// The prices that compiled code reads itself. Each has a field, so
    /// ```
    /// # use cairo_vm_c::raw::CvmBuiltinPrices;
    /// let (pedersen, bitwise, ec_op, poseidon) = (4050, 583, 4085, 491);
    /// let (add_mod, mul_mod, blake) = (230, 604, 3334);
    /// CvmBuiltinPrices { pedersen, bitwise, ec_op, poseidon, add_mod, mul_mod, blake };
    /// ```
    /// compiles, and the same without the price of Blake does not:
    /// ```compile_fail,E0063
    /// # use cairo_vm_c::raw::CvmBuiltinPrices;
    /// let (pedersen, bitwise, ec_op, poseidon) = (4050, 583, 4085, 491);
    /// let (add_mod, mul_mod, blake) = (230, 604, 3334);
    /// CvmBuiltinPrices { pedersen, bitwise, ec_op, poseidon, add_mod, mul_mod };
    /// ```
    pub struct CvmBuiltinPrices {
        pedersen: u64,
        bitwise: u64,
        ec_op: u64,
        poseidon: u64,
        add_mod: u64,
        mul_mod: u64,
        blake: u64,
    }
    pub struct CvmRules {
        syscalls: *const CvmPrice,
        syscall_count: usize,
        syscall_prepaid: u64,
        entry: u64,
        steps_call_gas: u64,
        builtins: CvmBuiltinPrices,
        max_depth: u64,
        max_event_keys: u64,
        max_event_data: u64,
        max_events: u64,
        block_hash_lag: u64,
        validate_block_unit: u64,
        validate_time_unit: u64,
        call_execute: u64,
        validate_deploy: u64,
        any_l1_address: u64,
    }
    pub struct CvmBlockInfo {
        number: u64,
        timestamp: u64,
        sequencer: Felt,
    }
    pub struct CvmBound {
        resource: Felt,
        max_amount: Felt,
        max_price: Felt,
    }
    pub struct CvmTxInfo {
        version: Felt,
        account: Felt,
        max_fee: Felt,
        signature: *const Felt,
        signature_count: usize,
        hash: Felt,
        chain_id: Felt,
        nonce: Felt,
        bounds: *const CvmBound,
        bound_count: usize,
        tip: Felt,
        paymaster: *const Felt,
        paymaster_count: usize,
        nonce_da_mode: Felt,
        fee_da_mode: Felt,
        deployment: *const Felt,
        deployment_count: usize,
        proof_facts: *const Felt,
        proof_fact_count: usize,
    }
    pub struct CvmCode {
        image: *const CvmClass,
        metering: u64,
        shown: u64,
    }
    pub struct CvmDeploy {
        deployer: Felt,
        class_hash: Felt,
        salt: Felt,
        args: *const Felt,
        count: usize,
    }
    pub struct CvmMetaTx {
        contract: Felt,
        selector: Felt,
        args: *const Felt,
        count: usize,
        signature: *const Felt,
        signature_count: usize,
    }
    pub struct CvmU256 {
        limb: [u64; 4],
    }
    pub struct CvmSecpPoint {
        x: CvmU256,
        y: CvmU256,
    }
    pub struct CvmSecp {
        curve: c_int,
        op: c_int,
        a: CvmSecpPoint,
        b: CvmSecpPoint,
        scalar: CvmU256,
        odd: c_int,
    }
    pub struct CvmWitness {
        call: usize,
        memory: *const Cvm,
        trace: *const CvmRegs,
        rows: usize,
        segments: usize,
        steps: usize,
        final_regs: CvmRegs,
        error: CvmError,
        panicked: c_int,
    }
    pub struct CvmCallbacks {
        context: *mut c_void,
        storage: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                contract: *const Felt,
                key: *const Felt,
                value: *mut Felt,
            ) -> c_int,
        >,
        class_hash: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                contract: *const Felt,
                class_hash: *mut Felt,
            ) -> c_int,
        >,
        class_code: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                class_hash: *const Felt,
                code: *mut CvmCode,
            ) -> c_int,
        >,
        block_hash: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                number: u64,
                hash: *mut Felt,
            ) -> c_int,
        >,
        deploy_address: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                deploy: *const CvmDeploy,
                contract: *mut Felt,
            ) -> c_int,
        >,
        meta_tx: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                meta: *const CvmMetaTx,
                info: *mut CvmTxInfo,
            ) -> c_int,
        >,
        secp: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                secp: *const CvmSecp,
                out: *mut CvmSecpPoint,
            ) -> c_int,
        >,
        witness: Option<
            unsafe extern "C" fn(
                context: *mut c_void,
                witness: *const CvmWitness,
            ) -> c_int,
        >,
    }
    pub struct CvmRequest {
        rules: *const CvmRules,
        host: *const CvmCallbacks,
        code: CvmCode,
        class_hash: Felt,
        mode: u64,
        kind: u64,
        selector: Felt,
        caller: Felt,
        contract: Felt,
        args: *const Felt,
        count: usize,
        gas: u64,
        steps: u64,
        block: *const CvmBlockInfo,
        tx: *const CvmTxInfo,
        flags: u64,
        seed: [u8; 32],
    }
    pub struct CvmUsage {
        count: u64,
        items: u64,
    }
    pub struct CvmResources {
        steps: u64,
        holes: u64,
        blakes: u64,
        builtins: *const u64,
        builtin_count: usize,
        syscalls: *const CvmUsage,
        syscall_count: usize,
    }
    pub struct CvmAccess {
        kind: u64,
        call: usize,
        contract: Felt,
        key: Felt,
        value: Felt,
        undone: c_int,
        apply: c_int,
    }
    pub struct CvmEmitted {
        call: usize,
        contract: Felt,
        keys: *const Felt,
        data: *const Felt,
        key_count: usize,
        data_count: usize,
    }
    pub struct CvmSent {
        call: usize,
        contract: Felt,
        to: Felt,
        payload: *const Felt,
        count: usize,
    }
    pub struct CvmCall {
        parent: usize,
        depth: u64,
        kind: u64,
        via: u64,
        caller: Felt,
        contract: Felt,
        class_hash: Felt,
        selector: Felt,
        args: *const Felt,
        count: usize,
        metering: u64,
        gas_given: u64,
        gas_used: u64,
        status: CvmStatus,
        undone: c_int,
        pc: u64,
        frames: *const u64,
        frame_count: usize,
        message: c_int,
        result: *const Felt,
        result_count: usize,
        own: CvmResources,
    }
    pub struct CvmRefused {
        kind: u64,
        via: u64,
        contract: Felt,
        class_hash: Felt,
        selector: Felt,
    }
    pub struct CvmFault {
        kind: CvmFaultKind,
        value: [Felt; 2],
        segment: [c_int; 2],
    }
    pub struct CvmFailure {
        reason: CvmReason,
        error: CvmError,
        field: *const c_char,
        call: usize,
        depth: u64,
        pc: u64,
        class_hash: Felt,
        contract: Felt,
        syscall: Felt,
        gas_left: u64,
        steps: u64,
        refused: CvmRefused,
        cell: u64,
        value: Felt,
    }
    pub struct CvmReceipt {
        status: CvmStatus,
        failure: CvmFailure,
        gas_used: u64,
        gas_left: u64,
        result: *const Felt,
        result_count: usize,
        total: CvmResources,
        by_steps: CvmResources,
        calls: usize,
        accesses: *const CvmAccess,
        access_count: usize,
        events: *const CvmEmitted,
        event_count: usize,
        messages: *const CvmSent,
        message_count: usize,
    }
    /// What one worker may use. Zero selects the default in brackets, so start
    /// from `Default`. A call that needs more gets no verdict, never a contract
    /// failure.
    pub struct CvmLimits {
        /// Address space for the memory of all depths. Only what calls touch
        /// becomes real memory \[2^32\].
        bytes: usize,
        /// Steps of all calls of one request \[2^24\].
        steps: usize,
        /// Call records \[1024\].
        calls: usize,
        /// Felts kept for the receipt \[2^20\].
        words: usize,
        /// Entries of the access log \[16384\].
        accesses: usize,
        /// \[4096\]
        events: usize,
        /// \[1024\]
        messages: usize,
        /// Secp points of the open calls \[4096\].
        points: usize,
        /// Of one call, like all that follow \[128\].
        segments: usize,
        /// Cells of the execution segment \[65536\].
        stack: usize,
        /// Cells of every other plain segment \[8192\].
        cells: usize,
        /// Cells of each builtin segment \[32768\].
        builtin_cells: usize,
        /// \[4096\]
        dict_keys: usize,
        /// \[16384\]
        dict_accesses: usize,
        /// Of one arithmetic circuit \[4096\].
        gates: usize,
        /// Pedersen results kept between calls, a power of 2 \[4096\].
        cache_pairs: usize,
        /// `CVM_WORKER_CHECKED` runs the plain reference loop, to compare with.
        flags: u64,
    }
}

may_be_zero! {
    // Plain values, and hints.
    Felt, CvmAddr, CvmRegs, CvmU256, CvmSecpPoint, CvmRef, CvmExpr, CvmHint, CvmLegacyHint,
    CvmLegacyMessage,
    // Zero is the default or "none" for every field.
    CvmLimits, CvmCallbacks,
    // Filled by the library.
    CvmClassError, CvmUsage, CvmResources, CvmRefused, CvmFailure, CvmFault, CvmReceipt,
}

must_be_filled! {
    CvmEntry, CvmPrice, CvmBuiltinPrices, CvmRules, CvmBlockInfo, CvmBound, CvmTxInfo, CvmCode,
    CvmRequest,
}

constants! {
    CVM_ABI_VERSION: u64 = 0x30000,
    CVM_ENTRY_BUILTINS: usize = 12,
    CVM_ENGINE_TABLES: u64 = 1,
    CVM_NO_PRICE: u64 = u64::MAX,
    CVM_FREE: u64 = u64::MAX - 1,
    CVM_ALLOWED: u64 = 1,
    CVM_FORBIDDEN: u64 = 2,
    CVM_EXECUTE: u64 = 1,
    CVM_VALIDATE: u64 = 2,
    CVM_COUNT_HOLES: u64 = 1,
    CVM_ABORT_INNER_FAILURE: u64 = 2,
    CVM_FAULT_NONE: CvmFaultKind = 0,
    CVM_FAULT_ASSERT: CvmFaultKind = 1,
    CVM_FAULT_RETURN_PC: CvmFaultKind = 2,
    CVM_FAULT_RETURN_FP: CvmFaultKind = 3,
    CVM_FAULT_OP0: CvmFaultKind = 4,
    CVM_FAULT_OP1: CvmFaultKind = 5,
    CVM_FAULT_DST: CvmFaultKind = 6,
    CVM_FAULT_DEREF: CvmFaultKind = 7,
    CVM_FAULT_NOT_PTR: CvmFaultKind = 8,
    CVM_FAULT_IMMEDIATE: CvmFaultKind = 9,
    CVM_FAULT_MUL: CvmFaultKind = 10,
    CVM_FAULT_JUMP: CvmFaultKind = 11,
    CVM_FAULT_DOMAIN: CvmFaultKind = 12,
    CVM_FAULT_KEY: CvmFaultKind = 13,
    CVM_FAULT_DEPLOY: CvmFaultKind = 14,
    CVM_FAULT_PARITY: CvmFaultKind = 15,
    CVM_FAULT_GAS: CvmFaultKind = 16,
    CVM_FAULT_BLOCK: CvmFaultKind = 17,
    CVM_FAULT_L1: CvmFaultKind = 18,
    CVM_NOT_COUNTED: u64 = u64::MAX,
    CVM_WORKER_TRACE: u64 = 1,
    CVM_WORKER_CHECKED: u64 = 2,
    CVM_NO_CALL: usize = usize::MAX,
    CVM_FRAMES: usize = 20,
    CVM_LEGACY_ALLOC: CvmLegacyKind = 0,
    CVM_LEGACY_SYSCALL: CvmLegacyKind = 1,
    CVM_LEGACY_NOT_ZERO: CvmLegacyKind = 2,
    CVM_LEGACY_NOT_EQUAL: CvmLegacyKind = 3,
    CVM_LEGACY_NN: CvmLegacyKind = 4,
    CVM_LEGACY_IS_NN: CvmLegacyKind = 5,
    CVM_LEGACY_IS_NN_OUT: CvmLegacyKind = 6,
    CVM_LEGACY_IS_250: CvmLegacyKind = 7,
    CVM_LEGACY_IS_SMALL: CvmLegacyKind = 8,
    CVM_LEGACY_SPLIT: CvmLegacyKind = 9,
    CVM_LEGACY_DIVREM: CvmLegacyKind = 10,
    CVM_LEGACY_SQRT: CvmLegacyKind = 11,
    CVM_LEGACY_ARCS: CvmLegacyKind = 12,
    CVM_LEGACY_ARC_FIRST: CvmLegacyKind = 13,
    CVM_LEGACY_ARC_SECOND: CvmLegacyKind = 14,
    CVM_LEGACY_ARC_LAST: CvmLegacyKind = 15,
    CVM_LEGACY_CARRY: CvmLegacyKind = 16,
    CVM_LEGACY_ECDSA: CvmLegacyKind = 17,
    CVM_LEGACY_ENTER: CvmLegacyKind = 18,
    CVM_LEGACY_EXIT: CvmLegacyKind = 19,
    CVM_LEGACY_MEMCPY: CvmLegacyKind = 20,
    CVM_LEGACY_CONTINUE: CvmLegacyKind = 21,
    CVM_LEGACY_POINT: CvmLegacyKind = 22,
    CVM_LEGACY_ASSERT_LE: CvmLegacyKind = 23,
    CVM_LEGACY_ASSERT_LE_08: CvmLegacyKind = 24,
    CVM_LEGACY_ASSERT_LT: CvmLegacyKind = 25,
    CVM_LEGACY_IS_LE: CvmLegacyKind = 26,
    CVM_LEGACY_POSITIVE: CvmLegacyKind = 27,
    CVM_LEGACY_IS_ZERO: CvmLegacyKind = 28,
    CVM_LEGACY_SPLIT_INT: CvmLegacyKind = 29,
    CVM_LEGACY_SPLIT_64: CvmLegacyKind = 30,
    CVM_LEGACY_SPLIT_128: CvmLegacyKind = 31,
    CVM_LEGACY_SPLIT_FELT: CvmLegacyKind = 32,
    CVM_LEGACY_BITS: CvmLegacyKind = 33,
    CVM_LEGACY_GE_10: CvmLegacyKind = 34,
    CVM_LEGACY_GE_2: CvmLegacyKind = 35,
    CVM_LEGACY_PARITY: CvmLegacyKind = 36,
    CVM_LEGACY_POW_BIT: CvmLegacyKind = 37,
    CVM_LEGACY_CARRY_LOW: CvmLegacyKind = 38,
    CVM_LEGACY_CARRY_128: CvmLegacyKind = 39,
    CVM_LEGACY_SUB_256: CvmLegacyKind = 40,
    CVM_LEGACY_SQRT_256: CvmLegacyKind = 41,
    CVM_LEGACY_SQRT_256_FELT: CvmLegacyKind = 42,
    CVM_LEGACY_NN_256: CvmLegacyKind = 43,
    CVM_LEGACY_NN_384: CvmLegacyKind = 44,
    CVM_LEGACY_DIV_256: CvmLegacyKind = 45,
    CVM_LEGACY_DIV_256_EXPANDED: CvmLegacyKind = 46,
    CVM_LEGACY_DIV_384: CvmLegacyKind = 47,
    CVM_LEGACY_DIV_768: CvmLegacyKind = 48,
    CVM_LEGACY_BLAKE_LE: CvmLegacyKind = 49,
    CVM_LEGACY_BLAKE_BE: CvmLegacyKind = 50,
    CVM_LEGACY_BLAKE_SMALL: CvmLegacyKind = 51,
    CVM_LEGACY_KECCAK_WRITE: CvmLegacyKind = 52,
    CVM_LEGACY_SHA_WORD: CvmLegacyKind = 53,
    CVM_LEGACY_KECCAK_WORD: CvmLegacyKind = 54,
    CVM_LEGACY_KECCAK_PARTIAL: CvmLegacyKind = 55,
    CVM_LEGACY_KECCAK_BYTES: CvmLegacyKind = 56,
    CVM_LEGACY_KECCAK_OUTPUT: CvmLegacyKind = 57,
    CVM_LEGACY_KECCAK_INPUT_3: CvmLegacyKind = 58,
    CVM_LEGACY_KECCAK_INPUT_6: CvmLegacyKind = 59,
    CVM_LEGACY_KECCAK_INPUT_9: CvmLegacyKind = 60,
    CVM_LEGACY_KECCAK_INPUT_12: CvmLegacyKind = 61,
    CVM_LEGACY_KECCAK_INPUT_15: CvmLegacyKind = 62,
    CVM_LEGACY_SIGNED_DIVREM: CvmLegacyKind = 63,
    CVM_NO_HINT: CvmHintKind = 9,
    CVM_EMPTY: c_int = 0,
    CVM_FELT: c_int = 1,
    CVM_PTR: c_int = 2,
    CVM_OK: CvmError = 0,
    CVM_INSTRUCTION: CvmError = 1,
    CVM_OPERAND: CvmError = 2,
    CVM_ADDRESS: CvmError = 3,
    CVM_MISSING: CvmError = 4,
    CVM_CONFLICT: CvmError = 5,
    CVM_ASSERT: CvmError = 6,
    CVM_MATH: CvmError = 7,
    CVM_EXTENSION: CvmError = 8,
    CVM_LIMIT: CvmError = 9,
    CVM_BUILTIN: CvmError = 10,
    CVM_HINT: CvmError = 11,
    CVM_IDENTITY: CvmError = 12,
    CVM_NONE: CvmBuiltin = 0,
    CVM_OUTPUT: CvmBuiltin = 1,
    CVM_RANGE128: CvmBuiltin = 2,
    CVM_RANGE96: CvmBuiltin = 3,
    CVM_BITWISE: CvmBuiltin = 4,
    CVM_PEDERSEN: CvmBuiltin = 5,
    CVM_POSEIDON: CvmBuiltin = 6,
    CVM_EC_OP: CvmBuiltin = 7,
    CVM_KECCAK: CvmBuiltin = 8,
    CVM_ARENA: CvmBuiltin = 9,
    CVM_ECDSA: CvmBuiltin = 10,
    CVM_ADD_MOD: CvmBuiltin = 11,
    CVM_MUL_MOD: CvmBuiltin = 12,
    CVM_IMM: CvmExprKind = 0,
    CVM_DEREF: CvmExprKind = 1,
    CVM_DOUBLE: CvmExprKind = 2,
    CVM_ADD_IMM: CvmExprKind = 3,
    CVM_MUL_IMM: CvmExprKind = 4,
    CVM_ADD_REF: CvmExprKind = 5,
    CVM_MUL_REF: CvmExprKind = 6,
    CVM_EXTERNAL: u64 = 1,
    CVM_CONSTRUCTOR: u64 = 2,
    CVM_L1_HANDLER: u64 = 3,
    CVM_SYS_CALL_CONTRACT: usize = 0,
    CVM_SYS_DEPLOY: usize = 1,
    CVM_SYS_EMIT_EVENT: usize = 2,
    CVM_SYS_GET_BLOCK_HASH: usize = 3,
    CVM_SYS_GET_CLASS_HASH_AT: usize = 4,
    CVM_SYS_GET_EXECUTION_INFO: usize = 5,
    CVM_SYS_KECCAK: usize = 6,
    CVM_SYS_LIBRARY_CALL: usize = 7,
    CVM_SYS_META_TX_V0: usize = 8,
    CVM_SYS_REPLACE_CLASS: usize = 9,
    CVM_SYS_SECP256K1_ADD: usize = 10,
    CVM_SYS_SECP256K1_GET_POINT_FROM_X: usize = 11,
    CVM_SYS_SECP256K1_GET_XY: usize = 12,
    CVM_SYS_SECP256K1_MUL: usize = 13,
    CVM_SYS_SECP256K1_NEW: usize = 14,
    CVM_SYS_SECP256R1_ADD: usize = 15,
    CVM_SYS_SECP256R1_GET_POINT_FROM_X: usize = 16,
    CVM_SYS_SECP256R1_GET_XY: usize = 17,
    CVM_SYS_SECP256R1_MUL: usize = 18,
    CVM_SYS_SECP256R1_NEW: usize = 19,
    CVM_SYS_SEND_MESSAGE_TO_L1: usize = 20,
    CVM_SYS_SHA256_PROCESS_BLOCK: usize = 21,
    CVM_SYS_SHA512_PROCESS_BLOCK: usize = 22,
    CVM_SYS_STORAGE_READ: usize = 23,
    CVM_SYS_STORAGE_WRITE: usize = 24,
    CVM_SYS_COUNT: usize = 25,
    CVM_SYS_DELEGATE_CALL: usize = 25,
    CVM_SYS_DELEGATE_L1_HANDLER: usize = 26,
    CVM_SYS_GET_BLOCK_NUMBER: usize = 27,
    CVM_SYS_GET_BLOCK_TIMESTAMP: usize = 28,
    CVM_SYS_GET_CALLER_ADDRESS: usize = 29,
    CVM_SYS_GET_CONTRACT_ADDRESS: usize = 30,
    CVM_SYS_GET_SEQUENCER_ADDRESS: usize = 31,
    CVM_SYS_GET_TX_INFO: usize = 32,
    CVM_SYS_GET_TX_SIGNATURE: usize = 33,
    CVM_SYS_LIBRARY_CALL_L1_HANDLER: usize = 34,
    CVM_SYS_WITH_LEGACY: usize = 35,
    CVM_HOST_OK: c_int = 0,
    CVM_HOST_NONE: c_int = 1,
    CVM_HOST_CANNOT: c_int = 2,
    CVM_HOST_FAIL: c_int = 3,
    CVM_BY_GAS: u64 = 1,
    CVM_BY_STEPS: u64 = 2,
    CVM_SHOW_VERSION_1: u64 = 1,
    CVM_SHOW_TWO_BOUNDS: u64 = 2,
    CVM_SECP256K1: c_int = 0,
    CVM_SECP256R1: c_int = 1,
    CVM_SECP_NEW: c_int = 0,
    CVM_SECP_FROM_X: c_int = 1,
    CVM_SECP_ADD: c_int = 2,
    CVM_SECP_MUL: c_int = 3,
    CVM_RETURNED: CvmStatus = 0,
    CVM_PANICKED: CvmStatus = 1,
    CVM_ENDED: CvmStatus = 2,
    CVM_UNSUPPORTED: CvmStatus = 3,
    CVM_HOST_FAILED: CvmStatus = 4,
    CVM_BAD_REQUEST: CvmStatus = 5,
    CVM_WHY_NOTHING: CvmReason = 0,
    CVM_WHY_VM: CvmReason = 1,
    CVM_WHY_STEPS: CvmReason = 2,
    CVM_WHY_DEPTH: CvmReason = 3,
    CVM_WHY_ARGUMENT: CvmReason = 4,
    CVM_WHY_EVENT: CvmReason = 5,
    CVM_WHY_NO_CONTRACT: CvmReason = 6,
    CVM_WHY_NO_CLASS: CvmReason = 7,
    CVM_WHY_ADDRESS_TAKEN: CvmReason = 8,
    CVM_WHY_CONSTRUCTOR: CvmReason = 9,
    CVM_WHY_VALIDATE: CvmReason = 10,
    CVM_WHY_LIMIT: CvmReason = 11,
    CVM_WHY_NO_CALLBACK: CvmReason = 12,
    CVM_WHY_HOST_CANNOT: CvmReason = 13,
    CVM_WHY_SYSCALL: CvmReason = 14,
    CVM_WHY_HINT: CvmReason = 15,
    CVM_WHY_SEED: CvmReason = 16,
    CVM_WHY_RETURN: CvmReason = 17,
    CVM_WHY_PRICE: CvmReason = 18,
    CVM_WHY_NO_BLOCK: CvmReason = 19,
    CVM_WHY_NO_TX: CvmReason = 20,
    CVM_WHY_NO_GAS: CvmReason = 21,
    CVM_WHY_NO_STEPS: CvmReason = 22,
    CVM_WHY_NO_SELECTOR: CvmReason = 23,
    CVM_WHY_HOST_FAIL: CvmReason = 24,
    CVM_WHY_REQUEST: CvmReason = 25,
    CVM_WHY_RULES: CvmReason = 26,
    CVM_WHY_BUSY: CvmReason = 27,
    CVM_ACCESS_READ: u64 = 0,
    CVM_ACCESS_WRITE: u64 = 1,
    CVM_ACCESS_CLASS_HASH: u64 = 2,
    CVM_ACCESS_DEPLOY: u64 = 3,
    CVM_ACCESS_REPLACE: u64 = 4,
    CVM_ACCESS_BLOCK_HASH: u64 = 5,
}

/// A tagged memory cell: 0 empty, 1 felt, 2 pointer (`CvmAddr` in the first limbs).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct CvmValue {
    pub kind: c_int,
    pub data: CvmPayload,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub union CvmPayload {
    pub f: Felt,
    pub p: CvmAddr,
}

unsafe extern "C" {
    pub fn cvm_abi_version() -> u64;
    pub fn cvm_engine_create(version: u64, flags: u64, out: *mut *mut CvmEngine) -> CvmError;
    pub fn cvm_engine_destroy(engine: *mut CvmEngine);
    pub fn cvm_engine_pedersen(engine: *const CvmEngine, out: *mut Felt, two: *const Felt)
        -> c_int;
    pub fn cvm_poseidon(out: *mut Felt, state: *const Felt) -> c_int;
    pub fn cvm_keccak_f(lanes: *mut u64);
    pub fn cvm_class_compile(
        engine: *const CvmEngine,
        code: *const Felt,
        words: usize,
        hints: *const CvmHint,
        hint_count: usize,
        entries: *const CvmEntry,
        count: usize,
        out: *mut *mut CvmClass,
        wrong: *mut CvmClassError,
    ) -> CvmError;
    pub fn cvm_legacy_compile(
        engine: *const CvmEngine,
        code: *const Felt,
        words: usize,
        hints: *const CvmLegacyHint,
        hint_count: usize,
        entries: *const CvmEntry,
        count: usize,
        messages: *const CvmLegacyMessage,
        message_count: usize,
        out: *mut *mut CvmClass,
        wrong: *mut CvmClassError,
    ) -> CvmError;
    pub fn cvm_class_legacy(image: *const CvmClass) -> c_int;
    pub fn cvm_hint_info(i: usize) -> *const CvmHintInfo;
    pub fn cvm_hint_refused(hint: *const CvmHint) -> *const c_char;
    pub fn cvm_class_destroy(image: *mut CvmClass);
    pub fn cvm_deploy_address(
        context: *mut c_void,
        deploy: *const CvmDeploy,
        contract: *mut Felt,
    ) -> c_int;
    pub fn cvm_status_text(status: CvmStatus) -> *const c_char;
    pub fn cvm_reason_text(reason: CvmReason) -> *const c_char;
    pub static cvm_large_limits: CvmLimits;
    pub fn cvm_limits_fault(limits: *const CvmLimits) -> *const c_char;
    pub fn cvm_worker_create(
        engine: *const CvmEngine,
        limits: *const CvmLimits,
        out: *mut *mut CvmWorker,
    ) -> CvmError;
    pub fn cvm_worker_destroy(worker: *mut CvmWorker);
    pub fn cvm_worker_call(
        worker: *mut CvmWorker,
        request: *const CvmRequest,
        receipt: *mut CvmReceipt,
    ) -> CvmStatus;
    pub fn cvm_worker_fault(worker: *const CvmWorker) -> *const CvmFault;
    pub fn cvm_call_at(worker: *const CvmWorker, i: usize) -> *const CvmCall;
    /// For witnesses: a cell of a segment, and the number of its cells.
    pub fn cvm_read(vm: *const Cvm, a: CvmAddr) -> CvmValue;
    pub fn cvm_size(vm: *const Cvm, segment: c_long) -> usize;
    // felt.h and curve.h
    pub fn felt_valid(a: *const Felt) -> c_int;
    pub fn felt_parse(r: *mut Felt, s: *const c_char) -> c_int;
    pub fn cvm_pedersen(out: *mut Felt, two: *const Felt) -> c_int;
    // Not in the stable interface. This crate compiles the C files itself, so it
    // always has the version that it was written for.
    pub(crate) fn cvm_keccak(out: *mut Felt, state: *const Felt) -> c_int;
    pub(crate) fn revert_text(
        out: *mut c_char,
        size: usize,
        worker: *const CvmWorker,
        request: *const CvmRequest,
        receipt: *const CvmReceipt,
        strip: c_int,
    ) -> usize;
}
