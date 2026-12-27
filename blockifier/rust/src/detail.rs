//! Borrowed only during the ordered callback. Nothing here reads parent
//! state or replays the transaction to infer an earlier value.
use super::{with_stage, Context, Felt, Resources};

#[derive(Debug)]
pub struct Detail {
    pub frames: Vec<Frame>,
    pub accesses: Vec<Access>,
}

#[derive(Debug)]
pub struct Frame {
    pub args: Vec<Felt>,
    pub initial_gas: u64,
    pub via: u64,
    pub own: Resources,
    pub undone: bool,
    pub panicked: bool,
    pub legacy: bool,
    pub syscalls: Vec<Syscall>,
}

#[derive(Debug)]
pub struct Syscall {
    pub selector: usize,
    pub count: usize,
    pub items: usize,
}

/// VM-local outcome. A transaction postcheck can still undo a successful
/// call. Never use this log in place of the finalized candidate diff.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Access {
    pub kind: u64,
    pub call: usize,
    pub contract: Felt,
    pub key: Felt,
    pub value: Felt,
    pub undone: i32,
    pub apply: i32,
}

#[repr(C)]
pub(super) struct RawFrame {
    args: *const Felt,
    count: usize,
    initial_gas: u64,
    via: u64,
    own: Resources,
    nsys: usize,
    sys: [[usize; 2]; 35],
    undone: i32,
    panicked: i32,
}

const _: () = {
    assert!(std::mem::size_of::<RawFrame>() == 736);
    assert!(std::mem::size_of::<Access>() == 120);
};

pub(super) type Sink =
    unsafe extern "C" fn(Context, usize, *const RawFrame, usize, *const Access, usize);

pub(super) unsafe extern "C" fn receive(
    ctx: Context,
    index: usize,
    frames: *const RawFrame,
    count: usize,
    log: *const Access,
    n: usize,
) {
    // SAFETY: C serializes sinks. Each nonempty range is initialized
    // in the current worker and stable until this callback returns.
    unsafe {
        with_stage(ctx, false, |s| {
            let rows = s.result.details.as_mut()?;
            let receipt = s.result.receipts.get(index)?;
            if rows.len() != index || count != receipt.calls.len() {
                return None;
            }
            let mut row = Detail {
                frames: Vec::with_capacity(count),
                accesses: Vec::new(),
            };
            if n != 0 {
                row.accesses = std::slice::from_raw_parts(log, n).to_vec();
                if row.accesses.iter().any(|a| a.call >= count) {
                    return None;
                }
            }
            for i in 0..count {
                let f = &*frames.add(i);
                if !matches!(f.nsys, 25 | 35) || f.own.steps != receipt.calls[i].steps as u64 {
                    return None;
                }
                let mut syscalls = Vec::new();
                for (selector, &[count, items]) in f.sys[..f.nsys].iter().enumerate() {
                    if count != 0 || items != 0 {
                        syscalls.push(Syscall {
                            selector,
                            count,
                            items,
                        });
                    }
                }
                row.frames.push(Frame {
                    args: std::slice::from_raw_parts(f.args, f.count).to_vec(),
                    initial_gas: f.initial_gas,
                    via: f.via,
                    own: f.own,
                    undone: f.undone != 0,
                    panicked: f.panicked != 0,
                    legacy: f.nsys == 35,
                    syscalls,
                });
            }
            rows.push(row);
            Some(())
        });
    }
}
