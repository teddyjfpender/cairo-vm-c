//! Layouts shared with include/engine.h. Use integers at every output
//! discriminant so unexpected C values never create invalid Rust enums.
use super::*;
use std::ffi::{c_int, c_long, c_ulong, c_void};

const _: () = {
    assert!(size_of::<usize>() == 8 && size_of::<c_long>() == 8 && size_of::<c_ulong>() == 8);
    assert!(size_of::<c_int>() == 4);
};

#[repr(C)]
pub(super) struct Request {
    pub caller: Felt,
    pub contract: Felt,
    pub gas: u64,
    pub steps: usize,
    pub args: *const Felt,
    pub count: usize,
    pub state: *const Slot,
    pub slots: usize,
    pub points: *const Felt,
    pub pairs: usize,
}

#[repr(C)]
#[derive(Default)]
pub(super) struct Receipt {
    pub steps: usize,
    pub syscalls: usize,
    pub gas_left: u64,
    pub panicked: i32,
    pub result: Span,
    pub writes: *const Slot,
    pub written: usize,
    pub events: *const Event,
    pub emitted: usize,
}

#[repr(C)]
#[derive(Default, Copy, Clone)]
pub(super) struct Witness {
    pub memory: *const c_void,
    pub trace: *const Registers,
    pub rows: usize,
    pub segments: usize,
    pub steps: usize,
    pub final_regs: Registers,
    pub error: i32,
    pub panicked: i32,
}

#[repr(C)]
pub(super) union Payload {
    pub felt: Felt,
    pub ptr: Address,
}

#[repr(C)]
pub(super) struct Value {
    pub kind: i32,
    pub data: Payload,
}

pub(super) type Handle = *mut c_void;

unsafe extern "C" {
    pub fn cvm_abi_version() -> u64;
    pub fn cvm_engine_create(version: u64, flags: u64, out: *mut Handle) -> i32;
    pub fn cvm_engine_destroy(engine: Handle);
    pub fn cvm_class_compile(
        engine: Handle,
        words: *const Felt,
        length: usize,
        hints: *const Hint,
        hint_count: usize,
        entries: *const Entry,
        count: usize,
        out: *mut Handle,
    ) -> i32;
    pub fn cvm_class_destroy(image: Handle);
    pub fn cvm_worker_create(
        image: Handle,
        kind: Kind,
        selector: *const Felt,
        profile: Profile,
        limits: *const Limits,
        out: *mut Handle,
    ) -> i32;
    pub fn cvm_worker_destroy(worker: Handle);
    pub fn cvm_worker_reset(worker: Handle);
    pub fn cvm_execute_call(worker: Handle, req: *const Request, out: *mut Receipt) -> i32;
    pub fn cvm_result_word(worker: Handle, i: usize, out: *mut Felt) -> i32;
    pub fn cvm_witness_export(
        worker: Handle,
        sink: unsafe extern "C" fn(*mut c_void, *const Witness) -> i32,
        context: *mut c_void,
    ) -> i32;
    pub fn cvm_read(memory: *const c_void, addr: Address) -> Value;
    pub fn cvm_size(memory: *const c_void, segment: i64) -> usize;
}

#[test]
fn native_headers_match() {
    use std::{
        io::Write,
        mem::offset_of,
        process::{Command, Stdio},
    };

    // Check the actual headers in this checkout without another Cargo dependency.
    let mut cc = Command::new(std::env::var_os("CC").unwrap_or_else(|| "cc".into()))
        .args([
            "-std=c89",
            "-pedantic-errors",
            "-I../../include",
            "-x",
            "c",
            "-fsyntax-only",
            "-",
        ])
        .stdin(Stdio::piped())
        .spawn()
        .unwrap();
    let mut input = cc.stdin.take().unwrap();
    writeln!(input, "#include \"engine.h\"").unwrap();
    macro_rules! layout {
        ($rust:ty, $c:ident $(, $field:ident)*) => {{
            writeln!(input, "typedef char size_{0}[(sizeof({0}) == {1}) ? 1 : -1];",
                stringify!($c), size_of::<$rust>()).unwrap();
            $(writeln!(input, "typedef char off_{0}_{1}[(offsetof({0},{1}) == {2}) ? 1 : -1];",
                stringify!($c), stringify!($field), offset_of!($rust, $field)).unwrap();)*
        }};
    }
    layout!(Felt, Felt);
    layout!(Address, CvmAddr);
    layout!(Registers, CvmRegs, ap, fp);
    layout!(Slot, CvmSlot, value);
    layout!(Event, CvmEvent, data);
    layout!(Entry, CvmEntry);
    layout!(Expression, CvmExpr, a, b, imm);
    layout!(Hint, CvmHint, kind, args, out);
    layout!(Limits, CvmLimits, cache_pairs, flags);
    layout!(Request, CvmRequest, gas, args, state, points, pairs);
    layout!(Receipt, CvmReceipt, gas_left, panicked, result, writes, events, emitted);
    layout!(Witness, CvmWitness, trace, rows, final_regs, error, panicked);
    layout!(Value, CvmValue);
    drop(input);
    assert!(cc.wait().unwrap().success());
}
