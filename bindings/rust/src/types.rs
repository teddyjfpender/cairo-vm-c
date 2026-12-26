/// Canonical residues, least significant limb first. The engine checks
/// canonicality when it consumes a field, including inputs to hints.
#[repr(C)]
#[derive(Default, Debug, Clone, Copy, PartialEq, Eq)]
pub struct Felt(pub [u64; 4]);

impl From<u64> for Felt {
    fn from(n: u64) -> Self {
        Self([n, 0, 0, 0])
    }
}

#[repr(u64)]
#[derive(Debug, Clone, Copy)]
pub enum Kind {
    External = 1,
    Constructor = 2,
    L1Handler = 3,
}

#[repr(u64)]
#[derive(Debug, Clone, Copy)]
pub enum Profile {
    Leaf = 1,
    Test222 = 2,
}

#[repr(u32)]
#[derive(Debug, Clone, Copy)]
pub enum Builtin {
    Range128 = 2,
    Range96,
    Bitwise,
    Pedersen,
    Poseidon,
    EcOp,
    Keccak,
    Arena,
    AddMod = 11,
    MulMod,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Entry {
    selector: Felt,
    kind: Kind,
    pc: u64,
    count: u64,
    builtins: [Builtin; 12],
}
impl Entry {
    pub fn new(
        kind: Kind,
        selector: Felt,
        pc: u64,
        builtins: &[Builtin],
    ) -> Result<Self, super::Error> {
        let mut dst = [Builtin::Range128; 12];
        let dst_used = dst.get_mut(..builtins.len()).ok_or(super::Error::LIMIT)?;
        dst_used.copy_from_slice(builtins);
        Ok(Self {
            selector,
            kind,
            pc,
            count: builtins.len() as u64,
            builtins: dst,
        })
    }
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, Default)]
pub enum ExprKind {
    #[default]
    Imm,
    Deref,
    Double,
    AddImm,
    MulImm,
    AddRef,
    MulRef,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Reference {
    /// 0 for AP or 1 for FP.
    pub fp: i32,
    pub offset: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Expression {
    pub kind: ExprKind,
    pub a: Reference,
    pub b: Reference,
    pub imm: Felt,
}

#[repr(u32)]
#[derive(Debug, Clone, Copy)]
pub enum HintKind {
    Alloc,
    Lt,
    Le,
    Split,
    DivMod,
    Wide,
    Div256,
    Div512,
    Syscall,
    Sqrt = 10,
    Sqrt256,
    LeAddress,
    FieldSqrt,
    Arcs,
    ArcFirst,
    ArcSecond,
    AllocConst,
    DictAlloc,
    DictInit,
    DictUpdate,
    DictIndex,
    DictSquash,
    DictAccess,
    DictSkip,
    DictDelta,
    DictContinue,
    DictNext,
    U256Inv,
    Circuit,
    Point,
}

/// Operands follow include/hints.h. Hints must be sorted by PC.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Hint {
    pub pc: usize,
    pub kind: HintKind,
    pub args: [Expression; 6],
    pub out: [Reference; 6],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Address {
    pub segment: i64,
    pub offset: u64,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Span {
    pub begin: Address,
    pub end: Address,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Event {
    pub keys: Span,
    pub data: Span,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Slot {
    pub key: Felt,
    pub value: Felt,
}
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Registers {
    pub pc: Address,
    pub ap: u64,
    pub fp: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Value {
    Felt(Felt),
    Pointer(Address),
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Limits {
    pub segments: usize,
    pub stack: usize,
    pub cells: usize,
    pub calldata: usize,
    pub steps: usize,
    pub writes: usize,
    pub events: usize,
    pub cache_pairs: usize,
    pub dict_keys: usize,
    pub dict_accesses: usize,
    pub gates: usize,
    pub flags: u64,
}
impl Limits {
    pub const TRACE: u64 = 1;
    pub const CHECKED: u64 = 2;
}

#[derive(Clone, Copy, Default)]
pub struct Request<'a> {
    pub caller: Felt,
    pub contract: Felt,
    /// Gross gas, including the 10,000 entry precharge.
    pub gas: u64,
    pub steps: usize,
    pub args: &'a [Felt],
    /// Strictly increasing by key. A leaf requires explicit prestate.
    pub state: &'a [Slot],
    /// Public RandomEcPoint witnesses in (x, y) pairs.
    pub points: &'a [[Felt; 2]],
}
