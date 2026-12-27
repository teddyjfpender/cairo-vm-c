use crate::{host::list, raw, Builtin, Failure, Felt, Kind, Metering, Syscall};
use std::{error, fmt, slice};

/// The verdict on a call: what it did, or how it failed.
///
/// `println!("{receipt}")` shows the parts that most people look for.
#[derive(Clone, Debug, PartialEq, Eq)]
#[must_use = "a receipt can say that the call failed: look at `outcome`"]
pub struct Receipt {
    pub outcome: Outcome,
    /// The gas that the call has to pay for, whatever its outcome.
    pub gas_used: u64,
    /// The rest of [`Call::gas`](crate::Call::gas).
    pub gas_left: u64,
    /// Every call that began, in that order: a parent stands before its children.
    pub calls: Vec<CallRecord>,
}

/// How a call ended.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Outcome {
    /// Success. Make the [`changes`](Output::changes).
    Returned(Output),
    /// The contract failed, and `result` has its reason. Change nothing, charge for
    /// the gas.
    Panicked(Output),
    /// A protocol rule ended the whole transaction, which no contract can catch.
    /// Change nothing, charge for the gas and for [`Failure::steps`].
    Ended(Failure),
}

/// What a call left behind that ran to its end.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Output {
    /// The returned words, or the words of the failure.
    pub result: Vec<Felt>,
    /// What all calls used, also those that failed.
    pub total: Resources,
    /// What the calls metered by steps used of it.
    pub by_steps: Resources,
    /// Everything that was read and written, in order. Reads and writes of failed
    /// calls are here too, because fees and block limits count them.
    pub accesses: Vec<Access>,
    /// The events that count, in order.
    pub events: Vec<Event>,
    /// The messages to L1 that count, in order.
    pub messages: Vec<Message>,
}

impl Output {
    /// The changes to make in your state, in order. Empty after a failure.
    pub fn changes(&self) -> impl Iterator<Item = &AccessKind> {
        self.accesses.iter().filter(|a| a.apply).map(|a| &a.what)
    }
}

/// The call failed, so there is no output to use. See [`Receipt::returned`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Reverted(pub Box<Outcome>);

impl Receipt {
    /// The output, or an error with the reason if the call failed.
    pub fn returned(&self) -> Result<&Output, Reverted> {
        match &self.outcome {
            Outcome::Returned(output) => Ok(output),
            failed => Err(Reverted(Box::new(failed.clone()))),
        }
    }
}

impl fmt::Display for Reverted {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "the call {}", self.0)
    }
}

impl error::Error for Reverted {}

/// What calls used.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Resources {
    /// Cairo instructions, without anything for the Starknet OS.
    pub steps: u64,
    /// Memory holes. `None` if a call metered by gas is among the calls and
    /// [`Call::count_holes`](crate::Call::count_holes) was false.
    pub holes: Option<u64>,
    /// Blake2s instructions.
    pub blakes: u64,
    builtins: [u64; BUILTINS],
    syscalls: [Usage; raw::CVM_SYS_COUNT],
}

const BUILTINS: usize = raw::CVM_MUL_MOD as usize + 1;

/// How often a syscall was made, and for how many items.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Usage {
    pub count: u64,
    /// Arguments, felts of a payload or Keccak rounds.
    pub items: u64,
}

impl Resources {
    /// The instances of a builtin.
    pub fn builtin(&self, builtin: Builtin) -> u64 {
        self.builtins[builtin as usize]
    }

    pub fn syscall(&self, syscall: Syscall) -> Usage {
        self.syscalls[syscall as usize]
    }

    /// The builtins that were used.
    pub fn builtins(&self) -> impl Iterator<Item = (Builtin, u64)> + '_ {
        let all = Builtin::ALL.into_iter().map(|b| (b, self.builtin(b)));
        all.filter(|(_, count)| *count != 0)
    }

    /// The syscalls that were made.
    pub fn syscalls(&self) -> impl Iterator<Item = (Syscall, Usage)> + '_ {
        let all = Syscall::ALL.into_iter().map(|s| (s, self.syscall(s)));
        all.filter(|(_, usage)| usage.count != 0)
    }
}

impl fmt::Debug for Resources {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        struct Map<T>(T);
        impl<K: fmt::Debug, V: fmt::Debug, T: Iterator<Item = (K, V)> + Clone> fmt::Debug for Map<T> {
            fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.debug_map().entries(self.0.clone()).finish()
            }
        }
        let builtins: Vec<_> = self.builtins().collect();
        let syscalls: Vec<_> = self.syscalls().collect();
        f.debug_struct("Resources")
            .field("steps", &self.steps)
            .field("holes", &self.holes)
            .field("blakes", &self.blakes)
            .field("builtins", &Map(builtins.into_iter()))
            .field("syscalls", &Map(syscalls.into_iter()))
            .finish()
    }
}

/// An entry of the log of the whole call tree.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Access {
    /// The number of the call that did it.
    pub call: usize,
    pub what: AccessKind,
    /// That call, or one around it, failed.
    pub undone: bool,
    /// A change that you have to make in your state. [`Output::changes`] has these.
    pub apply: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum AccessKind {
    Read {
        contract: Felt,
        key: Felt,
        value: Felt,
    },
    Write {
        contract: Felt,
        key: Felt,
        value: Felt,
    },
    /// GetClassHashAt. Zero where nothing is deployed.
    ClassHash {
        contract: Felt,
        class_hash: Felt,
    },
    Deploy {
        contract: Felt,
        class_hash: Felt,
    },
    /// ReplaceClass.
    Replace {
        contract: Felt,
        class_hash: Felt,
    },
    BlockHash {
        number: u64,
        hash: Felt,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Event {
    pub call: usize,
    pub contract: Felt,
    pub keys: Vec<Felt>,
    pub data: Vec<Felt>,
}

/// A message to L1.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Message {
    pub call: usize,
    pub contract: Felt,
    pub to: Felt,
    pub payload: Vec<Felt>,
}

/// How one call of the tree ended.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Status {
    Returned,
    /// It failed. A caller can go on after that.
    Panicked,
    /// It was still open when the whole request stopped.
    Open,
}

/// One contract call.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CallRecord {
    /// The number of the call that made it. `None` for the outermost.
    pub parent: Option<usize>,
    /// 1 for the outermost.
    pub depth: u64,
    pub kind: Kind,
    /// The syscall that made it. `None` for the outermost.
    pub via: Option<Syscall>,
    pub caller: Felt,
    pub contract: Felt,
    pub class_hash: Felt,
    pub selector: Felt,
    pub args: Vec<Felt>,
    /// As it ran: every call below one that is metered by steps is so too.
    pub metering: Metering,
    pub gas_given: u64,
    pub gas_used: u64,
    pub status: Status,
    /// It failed, or one around it did.
    pub undone: bool,
    /// Where an open call stood, an offset in its code. Zero for all others.
    pub pc: u64,
    /// The call instructions of the open Cairo functions of an open call, the
    /// innermost first, at most 20.
    pub frames: Vec<u64>,
    /// The returned words, or its own words of failure.
    pub result: Vec<Felt>,
    /// Without the calls that it made.
    pub own: Resources,
}

impl Kind {
    pub(crate) fn read(kind: u64) -> Kind {
        match kind {
            raw::CVM_CONSTRUCTOR => Kind::Constructor,
            raw::CVM_L1_HANDLER => Kind::L1Handler,
            _ => Kind::External,
        }
    }
}

/* ---- Reading what C lends ------------------------------------------------ */

/// SAFETY: `count` values at `items`, which may be NULL if there are none.
unsafe fn copy<T, U>(items: *const T, count: usize, f: impl FnMut(&T) -> U) -> Vec<U> {
    if count == 0 {
        return Vec::new();
    }
    unsafe { slice::from_raw_parts(items, count) }
        .iter()
        .map(f)
        .collect()
}

/// SAFETY: as for `copy`.
unsafe fn felts(items: *const raw::Felt, count: usize) -> Vec<Felt> {
    unsafe { list(items, count) }.to_vec()
}

/// This crate compiles the C files itself, so both sides have the same tables.
const SAME: &str = "a list of the length that raw.rs says";

/// SAFETY: a struct that the library has filled.
unsafe fn resources(r: &raw::CvmResources) -> Resources {
    let builtins = unsafe { copy(r.builtins, r.builtin_count, |n| *n) };
    let syscalls = unsafe {
        copy(r.syscalls, r.syscall_count, |u| Usage {
            count: u.count,
            items: u.items,
        })
    };
    Resources {
        steps: r.steps,
        holes: (r.holes != raw::CVM_NOT_COUNTED).then_some(r.holes),
        blakes: r.blakes,
        builtins: builtins.try_into().expect(SAME),
        syscalls: syscalls.try_into().expect(SAME),
    }
}

/// SAFETY: the last call of this worker made `count` records.
pub(crate) unsafe fn calls(worker: *const raw::CvmWorker, count: usize) -> Vec<CallRecord> {
    let read = |i| {
        // SAFETY: a record of the last call. Its pointers have their lengths.
        let c = unsafe { raw::cvm_call_at(worker, i).as_ref() }?;
        let parent = (c.parent != raw::CVM_NO_CALL).then_some(c.parent);
        Some(CallRecord {
            parent,
            depth: c.depth,
            kind: Kind::read(c.kind),
            via: parent.map(|_| Syscall::ALL[c.via as usize]),
            caller: Felt::wrap(c.caller),
            contract: Felt::wrap(c.contract),
            class_hash: Felt::wrap(c.class_hash),
            selector: Felt::wrap(c.selector),
            args: unsafe { felts(c.args, c.count) },
            metering: match c.metering {
                raw::CVM_BY_STEPS => Metering::Steps,
                _ => Metering::Gas,
            },
            gas_given: c.gas_given,
            gas_used: c.gas_used,
            status: match c.status {
                raw::CVM_RETURNED => Status::Returned,
                raw::CVM_PANICKED => Status::Panicked,
                _ => Status::Open,
            },
            undone: c.undone != 0,
            pc: c.pc,
            frames: unsafe { copy(c.frames, c.frame_count, |pc| *pc) },
            result: unsafe { felts(c.result, c.result_count) },
            own: unsafe { resources(&c.own) },
        })
    };
    (0..count).map_while(read).collect()
}

fn access(a: &raw::CvmAccess) -> Access {
    let [contract, key, value] = [a.contract, a.key, a.value].map(Felt::wrap);
    Access {
        call: a.call,
        what: match a.kind {
            raw::CVM_ACCESS_READ => AccessKind::Read {
                contract,
                key,
                value,
            },
            raw::CVM_ACCESS_WRITE => AccessKind::Write {
                contract,
                key,
                value,
            },
            raw::CVM_ACCESS_CLASS_HASH => AccessKind::ClassHash {
                contract,
                class_hash: value,
            },
            raw::CVM_ACCESS_DEPLOY => AccessKind::Deploy {
                contract,
                class_hash: value,
            },
            raw::CVM_ACCESS_REPLACE => AccessKind::Replace {
                contract,
                class_hash: value,
            },
            _ => AccessKind::BlockHash {
                number: key.limbs()[0],
                hash: value,
            },
        },
        undone: a.undone != 0,
        apply: a.apply != 0,
    }
}

/// SAFETY: `r` is the receipt of the last call of this worker, with a verdict.
pub(crate) unsafe fn read(worker: *const raw::CvmWorker, r: &raw::CvmReceipt, gas: u64) -> Receipt {
    let calls = unsafe { calls(worker, r.calls) };
    if r.status == raw::CVM_ENDED {
        let mut failure = Failure::read(&r.failure);
        // SAFETY: a protocol stop keeps its complete, read-only access log.
        failure.accesses = unsafe { copy(r.accesses, r.access_count, access) };
        return Receipt {
            gas_used: gas - failure.gas_left,
            gas_left: failure.gas_left,
            outcome: Outcome::Ended(failure),
            calls,
        };
    }
    // SAFETY: after these two statuses everything but `failure` is set, and every
    // pointer has its length.
    let output = unsafe {
        Output {
            result: felts(r.result, r.result_count),
            total: resources(&r.total),
            by_steps: resources(&r.by_steps),
            accesses: copy(r.accesses, r.access_count, access),
            events: copy(r.events, r.event_count, |e| Event {
                call: e.call,
                contract: Felt::wrap(e.contract),
                keys: felts(e.keys, e.key_count),
                data: felts(e.data, e.data_count),
            }),
            messages: copy(r.messages, r.message_count, |m| Message {
                call: m.call,
                contract: Felt::wrap(m.contract),
                to: Felt::wrap(m.to),
                payload: felts(m.payload, m.count),
            }),
        }
    };
    Receipt {
        outcome: match r.status {
            raw::CVM_RETURNED => Outcome::Returned(output),
            _ => Outcome::Panicked(output),
        },
        gas_used: r.gas_used,
        gas_left: r.gas_left,
        calls,
    }
}

/* ---- For people ---------------------------------------------------------- */

/// Felts, and the text of those that are one.
struct Words<'a>(&'a [Felt]);

impl fmt::Display for Words<'_> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        for (i, x) in self.0.iter().enumerate() {
            f.write_str(if i > 0 { ", " } else { "" })?;
            // One or two letters are more likely a number.
            match x.as_text().filter(|text| text.len() > 2) {
                Some(text) => write!(f, "'{text}'")?,
                None => write!(f, "{x}")?,
            }
        }
        Ok(())
    }
}

impl fmt::Display for Outcome {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Outcome::Returned(output) => write!(f, "returned [{}]", Words(&output.result)),
            Outcome::Panicked(output) => write!(f, "panicked with [{}]", Words(&output.result)),
            Outcome::Ended(failure) => write!(f, "ended: {failure}"),
        }
    }
}

impl fmt::Display for Receipt {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        writeln!(f, "{}", self.outcome)?;
        write!(f, "gas      {} used, {} left", self.gas_used, self.gas_left)?;
        let (Outcome::Returned(output) | Outcome::Panicked(output)) = &self.outcome else {
            return Ok(());
        };
        write!(f, "\nsteps    {}", output.total.steps)?;
        for (i, (builtin, count)) in output.total.builtins().enumerate() {
            write!(
                f,
                "{}{builtin} {count}",
                if i > 0 { ", " } else { "\nbuiltins " }
            )?;
        }
        for (i, (syscall, usage)) in output.total.syscalls().enumerate() {
            let comma = if i > 0 { ", " } else { "\nsyscalls " };
            write!(f, "{comma}{syscall} {}", usage.count)?;
        }
        for (i, change) in output.changes().enumerate() {
            f.write_str(if i > 0 { "\n         " } else { "\nchanges  " })?;
            match change {
                AccessKind::Write {
                    contract,
                    key,
                    value,
                } => write!(f, "slot {key} of {contract} = {value}")?,
                AccessKind::Deploy {
                    contract,
                    class_hash,
                }
                | AccessKind::Replace {
                    contract,
                    class_hash,
                } => write!(f, "class of {contract} = {class_hash}")?,
                _ => {} // no change
            }
        }
        for (i, event) in output.events.iter().enumerate() {
            f.write_str(if i > 0 { "\n         " } else { "\nevents   " })?;
            write!(
                f,
                "{}: [{}] [{}]",
                event.contract,
                Words(&event.keys),
                Words(&event.data)
            )?;
        }
        Ok(())
    }
}
