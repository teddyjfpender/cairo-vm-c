use crate::{raw, Felt};
use std::fmt;

/// What something costs in one protocol version. There is no zero: a price that
/// was forgotten must not look like one.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Price {
    /// At least 1.
    Gas(u32),
    /// A builtin or an item that costs nothing.
    Free,
    /// This protocol version has no such syscall or builtin. A contract that wants
    /// it gets no verdict.
    Absent,
}

impl Price {
    const fn raw(self) -> u64 {
        match self {
            Price::Gas(gas) => gas as u64,
            Price::Free => raw::CVM_FREE,
            Price::Absent => raw::CVM_NO_PRICE,
        }
    }

    const fn plain(self) -> raw::CvmPrice {
        raw::CvmPrice {
            base: self.raw(),
            item: 0,
        }
    }
}

/// The price of a syscall that also costs something for each of its items.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ItemPrice {
    pub base: Price,
    pub item: Price,
}

impl ItemPrice {
    const fn plain(self) -> raw::CvmPrice {
        raw::CvmPrice {
            base: self.base.raw(),
            item: self.item.raw(),
        }
    }
}

macro_rules! syscalls {
    ($($(#[$about:meta])* $name:ident $field:ident: $price:ident = $number:ident,)*) => {
        /// A syscall, as Starknet names it.
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        #[non_exhaustive]
        pub enum Syscall {
            $($name = raw::$number as isize,)*
        }

        impl Syscall {
            pub const ALL: [Syscall; raw::CVM_SYS_COUNT] = [$(Syscall::$name,)*];
        }

        /// The full gas price of each syscall, with what compiled code has paid
        /// already ([`Rules::syscall_prepaid`]).
        #[derive(Clone, Copy, Debug, PartialEq, Eq)]
        pub struct SyscallPrices {
            $($(#[$about])* pub $field: $price,)*
        }

        impl SyscallPrices {
            pub(crate) fn raw(&self) -> [raw::CvmPrice; raw::CVM_SYS_COUNT] {
                let mut out = [Price::Absent.plain(); raw::CVM_SYS_COUNT];
                $(out[raw::$number] = self.$field.plain();)*
                out
            }
        }
    };
}

syscalls! {
    CallContract call_contract: Price = CVM_SYS_CALL_CONTRACT,
    /// Items: the arguments of the constructor.
    Deploy deploy: ItemPrice = CVM_SYS_DEPLOY,
    EmitEvent emit_event: Price = CVM_SYS_EMIT_EVENT,
    GetBlockHash get_block_hash: Price = CVM_SYS_GET_BLOCK_HASH,
    GetClassHashAt get_class_hash_at: Price = CVM_SYS_GET_CLASS_HASH_AT,
    GetExecutionInfo get_execution_info: Price = CVM_SYS_GET_EXECUTION_INFO,
    /// Items: the rounds.
    Keccak keccak: ItemPrice = CVM_SYS_KECCAK,
    LibraryCall library_call: Price = CVM_SYS_LIBRARY_CALL,
    /// Items: the arguments.
    MetaTxV0 meta_tx_v0: ItemPrice = CVM_SYS_META_TX_V0,
    ReplaceClass replace_class: Price = CVM_SYS_REPLACE_CLASS,
    Secp256k1Add secp256k1_add: Price = CVM_SYS_SECP256K1_ADD,
    Secp256k1GetPointFromX secp256k1_get_point_from_x: Price = CVM_SYS_SECP256K1_GET_POINT_FROM_X,
    Secp256k1GetXy secp256k1_get_xy: Price = CVM_SYS_SECP256K1_GET_XY,
    Secp256k1Mul secp256k1_mul: Price = CVM_SYS_SECP256K1_MUL,
    Secp256k1New secp256k1_new: Price = CVM_SYS_SECP256K1_NEW,
    Secp256r1Add secp256r1_add: Price = CVM_SYS_SECP256R1_ADD,
    Secp256r1GetPointFromX secp256r1_get_point_from_x: Price = CVM_SYS_SECP256R1_GET_POINT_FROM_X,
    Secp256r1GetXy secp256r1_get_xy: Price = CVM_SYS_SECP256R1_GET_XY,
    Secp256r1Mul secp256r1_mul: Price = CVM_SYS_SECP256R1_MUL,
    Secp256r1New secp256r1_new: Price = CVM_SYS_SECP256R1_NEW,
    /// Items: the felts of the payload.
    SendMessageToL1 send_message_to_l1: ItemPrice = CVM_SYS_SEND_MESSAGE_TO_L1,
    Sha256ProcessBlock sha256_process_block: Price = CVM_SYS_SHA256_PROCESS_BLOCK,
    Sha512ProcessBlock sha512_process_block: Price = CVM_SYS_SHA512_PROCESS_BLOCK,
    StorageRead storage_read: Price = CVM_SYS_STORAGE_READ,
    StorageWrite storage_write: Price = CVM_SYS_STORAGE_WRITE,
}

impl Syscall {
    /// The syscall with this selector, which is its name as a short string.
    pub fn from_selector(selector: Felt) -> Option<Syscall> {
        let name = selector.as_text()?;
        Syscall::ALL.into_iter().find(|s| s.to_string() == name)
    }
}

impl fmt::Display for Syscall {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Debug::fmt(self, f)
    }
}

/// The prices that compiled code reads itself.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BuiltinPrices {
    pub pedersen: Price,
    pub bitwise: Price,
    pub ec_op: Price,
    pub poseidon: Price,
    pub add_mod: Price,
    pub mul_mod: Price,
    pub blake: Price,
}

/// Whether a protocol version allows something.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Permission {
    Allowed = raw::CVM_ALLOWED as isize,
    Forbidden = raw::CVM_FORBIDDEN as isize,
}

/// The prices and limits of one protocol version, such as [`STARKNET_0_14_4`].
///
/// There is no `Default` and nothing is optional, so the compiler finds what you
/// forgot. A table without the price of Blake does not compile:
/// ```compile_fail,E0063
/// use cairo_vm_c::{BuiltinPrices, Price::*};
/// let prices = BuiltinPrices {
///     pedersen: Gas(4050), bitwise: Gas(583), ec_op: Gas(4085),
///     poseidon: Gas(491), add_mod: Gas(230), mul_mod: Gas(604),
/// };
/// ```
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Rules {
    pub syscalls: SyscallPrices,
    /// Part of each syscall's price that compiled code has paid before it asks.
    pub syscall_prepaid: u32,
    /// Charged when an entry point starts.
    pub entry: u32,
    /// The gas counter that a call metered by steps starts with.
    pub steps_call_gas: u64,
    pub builtins: BuiltinPrices,
    /// The outermost call has depth 1. At most 256.
    pub max_depth: u64,
    pub max_event_keys: u64,
    pub max_event_data: u64,
    pub max_events: u64,
    /// The newest block hash that a contract can read is this many blocks old.
    pub block_hash_lag: u64,
    /// While validating, contracts see the block number rounded down to this. 1
    /// shows it as it is.
    pub validate_block_unit: u64,
    /// The same for the time.
    pub validate_time_unit: u64,
    /// CallContract of `__execute__`.
    pub call_execute: Permission,
    /// Deploy while validating.
    pub validate_deploy: Permission,
    /// A message to a felt that is no L1 address.
    pub any_l1_address: Permission,
}

impl Rules {
    pub(crate) fn raw(&self, syscalls: &[raw::CvmPrice; raw::CVM_SYS_COUNT]) -> raw::CvmRules {
        let b = &self.builtins;
        raw::CvmRules {
            syscalls: syscalls.as_ptr(),
            syscall_count: syscalls.len(),
            syscall_prepaid: self.syscall_prepaid.into(),
            entry: self.entry.into(),
            steps_call_gas: self.steps_call_gas,
            builtins: raw::CvmBuiltinPrices {
                pedersen: b.pedersen.raw(),
                bitwise: b.bitwise.raw(),
                ec_op: b.ec_op.raw(),
                poseidon: b.poseidon.raw(),
                add_mod: b.add_mod.raw(),
                mul_mod: b.mul_mod.raw(),
                blake: b.blake.raw(),
            },
            max_depth: self.max_depth,
            max_event_keys: self.max_event_keys,
            max_event_data: self.max_event_data,
            max_events: self.max_events,
            block_hash_lag: self.block_hash_lag,
            validate_block_unit: self.validate_block_unit,
            validate_time_unit: self.validate_time_unit,
            call_execute: self.call_execute as u64,
            validate_deploy: self.validate_deploy as u64,
            any_l1_address: self.any_l1_address as u64,
        }
    }
}

const fn with_items(base: u32, item: u32) -> ItemPrice {
    ItemPrice {
        base: Price::Gas(base),
        item: Price::Gas(item),
    }
}

/// The rules of Starknet 0.14.4. A test compares them with those of Starknet's own
/// implementation. For another version copy the table and change the numbers.
pub const STARKNET_0_14_4: Rules = Rules {
    syscalls: SyscallPrices {
        call_contract: Price::Gas(91_360),
        deploy: with_items(147_120, 4_850),
        emit_event: Price::Gas(10_000),
        get_block_hash: Price::Gas(10_810),
        get_class_hash_at: Price::Gas(10_000),
        get_execution_info: Price::Gas(11_240),
        keccak: with_items(10_000, 165_137),
        library_call: Price::Gas(88_660),
        meta_tx_v0: with_items(168_550, 4_850),
        replace_class: Price::Gas(10_000),
        secp256k1_add: Price::Gas(42_030),
        secp256k1_get_point_from_x: Price::Gas(40_500),
        secp256k1_get_xy: Price::Gas(20_470),
        secp256k1_mul: Price::Gas(8_142_650),
        secp256k1_new: Price::Gas(46_950),
        secp256r1_add: Price::Gas(62_490),
        secp256r1_get_point_from_x: Price::Gas(53_380),
        secp256r1_get_xy: Price::Gas(20_670),
        secp256r1_mul: Price::Gas(13_510_870),
        secp256r1_new: Price::Gas(59_830),
        send_message_to_l1: with_items(12_770, 600),
        sha256_process_block: Price::Gas(839_995),
        sha512_process_block: Price::Gas(2_413_810),
        storage_read: Price::Gas(24_070),
        storage_write: Price::Gas(59_970),
    },
    syscall_prepaid: 10_000,
    entry: 10_000,
    steps_call_gas: 10_000_000_000,
    builtins: BuiltinPrices {
        pedersen: Price::Gas(4_050),
        bitwise: Price::Gas(583),
        ec_op: Price::Gas(4_085),
        poseidon: Price::Gas(491),
        add_mod: Price::Gas(230),
        mul_mod: Price::Gas(604),
        blake: Price::Gas(3_334),
    },
    max_depth: 50,
    max_event_keys: 50,
    max_event_data: 300,
    max_events: 3_000,
    block_hash_lag: 10,
    validate_block_unit: 100,
    validate_time_unit: 3_600,
    call_execute: Permission::Forbidden,
    validate_deploy: Permission::Forbidden,
    any_l1_address: Permission::Forbidden,
};

/// A builtin of the Cairo VM that a contract can use.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum Builtin {
    RangeCheck = raw::CVM_RANGE128 as isize,
    RangeCheck96 = raw::CVM_RANGE96 as isize,
    Bitwise = raw::CVM_BITWISE as isize,
    Pedersen = raw::CVM_PEDERSEN as isize,
    Poseidon = raw::CVM_POSEIDON as isize,
    EcOp = raw::CVM_EC_OP as isize,
    SegmentArena = raw::CVM_ARENA as isize,
    AddMod = raw::CVM_ADD_MOD as isize,
    MulMod = raw::CVM_MUL_MOD as isize,
}

impl Builtin {
    pub const ALL: [Builtin; 9] = [
        Builtin::RangeCheck,
        Builtin::RangeCheck96,
        Builtin::Bitwise,
        Builtin::Pedersen,
        Builtin::Poseidon,
        Builtin::EcOp,
        Builtin::SegmentArena,
        Builtin::AddMod,
        Builtin::MulMod,
    ];

    /// The name in a CASM file.
    pub const fn name(self) -> &'static str {
        match self {
            Builtin::RangeCheck => "range_check",
            Builtin::RangeCheck96 => "range_check96",
            Builtin::Bitwise => "bitwise",
            Builtin::Pedersen => "pedersen",
            Builtin::Poseidon => "poseidon",
            Builtin::EcOp => "ec_op",
            Builtin::SegmentArena => "segment_arena",
            Builtin::AddMod => "add_mod",
            Builtin::MulMod => "mul_mod",
        }
    }

    pub fn from_name(name: &str) -> Option<Builtin> {
        Builtin::ALL.into_iter().find(|b| b.name() == name)
    }
}

impl fmt::Display for Builtin {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.name())
    }
}
