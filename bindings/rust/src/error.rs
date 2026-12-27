use crate::{class::text, host::Stop, raw, receipt::CallRecord, Felt, Kind, Syscall};
use std::fmt;

/// Why there is no verdict on a call. Never charge anybody for it.
#[derive(Debug)]
#[non_exhaustive]
pub enum Error {
    /// The library cannot decide this call. Run it on your other VM, or give what
    /// [`Failure::field`] names.
    Unsupported(Box<Undecided>),
    /// Your host failed, or gave an answer out of range. The call can be repeated.
    Host(Box<HostError>),
    /// Nothing ran: a field of [`Call`](crate::Call) or [`Rules`](crate::Rules) is
    /// wrong.
    BadCall {
        /// Such as `rules.max_events`, `tx.version` or `contract`.
        field: &'static str,
        /// Whose price it is, for `rules.syscalls[]`.
        syscall: Option<Syscall>,
    },
    /// A number in [`Limits`](crate::Limits) is too small or too large, or
    /// `cache_pairs` is no power of 2.
    BadLimits {
        /// Such as `limits.stack`.
        field: &'static str,
    },
    OutOfMemory,
}

/// A call without a verdict.
#[derive(Debug)]
pub struct Undecided {
    pub failure: Failure,
    /// What the host said, if it stopped the call with
    /// [`Stop::Cannot`](crate::Stop::Cannot).
    pub why: Option<String>,
    /// All calls that began. The counts of those that were still open are not
    /// complete.
    pub calls: Vec<CallRecord>,
}

/// A host that failed.
#[derive(Debug)]
pub struct HostError {
    pub failure: Failure,
    /// The error that a method of the host gave. `None` if it gave an answer out of
    /// range.
    pub source: Option<Box<dyn std::error::Error + Send + Sync>>,
    pub calls: Vec<CallRecord>,
}

pub(crate) fn without_verdict(
    status: raw::CvmStatus,
    mut failure: Failure,
    calls: Vec<CallRecord>,
    stop: Option<Stop>,
) -> Error {
    if status == raw::CVM_HOST_FAILED {
        let source = match stop {
            Some(Stop::Failed(source)) => Some(source),
            _ => None,
        };
        return Error::Host(Box::new(HostError {
            failure,
            source,
            calls,
        }));
    }
    let why = match stop {
        Some(Stop::Cannot(why)) => Some(why.into_owned()),
        Some(Stop::NotAnswered) => {
            // C has a callback for every method, so it cannot tell.
            failure.reason = Reason::NoCallback;
            None
        }
        _ => None,
    };
    Error::Unsupported(Box::new(Undecided {
        failure,
        why,
        calls,
    }))
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Unsupported(x) => {
                write!(f, "no verdict on this call: {}", x.failure)?;
                match &x.why {
                    Some(why) => write!(f, ". The host says: {why}"),
                    None => Ok(()),
                }
            }
            Error::Host(x) => match &x.source {
                Some(source) => write!(f, "{} failed: {source}", x.failure.method()),
                None => write!(f, "{} gave an answer out of range", x.failure.method()),
            },
            Error::BadCall { field, syscall } => {
                write!(f, "nothing ran, because `{field}` is wrong")?;
                match syscall {
                    Some(syscall) => write!(f, " for {syscall}"),
                    None => Ok(()),
                }
            }
            Error::BadLimits { field } => write!(
                f,
                "`{field}` is out of range{}",
                if *field == "limits.cache_pairs" {
                    ", or no power of 2"
                } else {
                    ""
                }
            ),
            Error::OutOfMemory => f.write_str("there is not enough memory"),
        }
    }
}

impl std::error::Error for Error {
    fn source(&self) -> Option<&(dyn std::error::Error + 'static)> {
        match self {
            Error::Host(x) => x.source.as_deref().map(|e| e as _),
            _ => None,
        }
    }
}

/// What stopped a call, and where.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub struct Failure {
    pub reason: Reason,
    /// How a Cairo instruction or hint failed.
    pub fault: Option<Fault>,
    /// What the reason is about: a field such as `rules.max_events`, `limits.stack`
    /// (of [`Limits`](crate::Limits)) or `block`, or a method of the host, such as `host.storage`.
    pub field: Option<&'static str>,
    /// The innermost open call, if one was open.
    pub place: Option<Place>,
    /// The selector of the syscall that was being answered.
    pub syscall: Option<Felt>,
    /// The gas counter after the last syscall: a transaction that a protocol rule
    /// ended pays for the rest.
    pub gas_left: u64,
    /// Steps taken by calls metered by steps.
    pub steps: u64,
    /// The call that was wanted and never began.
    pub refused: Option<Refused>,
    /// For [`Reason::Argument`]: the cell of the syscall's request that is wrong,
    /// where 0 is the selector and 1 the gas.
    pub cell: u64,
    /// The wrong felt of that cell, the size of an event that is over the limit, or
    /// the hash of a class that is not declared. Zero for all else.
    pub value: Felt,
    /// Access log before a protocol stop, in execution order. All entries are
    /// undone and none should be applied. Empty for infrastructure errors.
    pub accesses: Vec<crate::Access>,
}

/// Where a call stood.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Place {
    /// Its number in the list of calls.
    pub call: usize,
    /// 1 for the outermost.
    pub depth: u64,
    /// The instruction, an offset in the code.
    pub pc: u64,
    pub contract: Felt,
    pub class_hash: Felt,
}

/// A call that never began.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Refused {
    pub kind: Kind,
    /// The syscall that wanted it. `None` for the outermost call.
    pub via: Option<Syscall>,
    pub contract: Felt,
    /// Zero where nothing is deployed.
    pub class_hash: Felt,
    /// Zero for a constructor that the class does not have.
    pub selector: Felt,
}

impl Failure {
    pub(crate) fn read(f: &raw::CvmFailure) -> Failure {
        let open = f.call != raw::CVM_NO_CALL;
        let some = |x: raw::Felt| Some(Felt::wrap(x)).filter(|&x| x != Felt::ZERO);
        Failure {
            reason: Reason::read(f.reason),
            fault: Fault::read(f.error),
            // SAFETY: a constant of the library.
            field: unsafe { text(f.field) },
            place: open.then(|| Place {
                call: f.call,
                depth: f.depth,
                pc: f.pc,
                contract: Felt::wrap(f.contract),
                class_hash: Felt::wrap(f.class_hash),
            }),
            syscall: some(f.syscall),
            gas_left: f.gas_left,
            steps: f.steps,
            refused: (f.refused.kind != 0).then(|| Refused {
                kind: Kind::read(f.refused.kind),
                via: open.then(|| Syscall::ALL[f.refused.via as usize]),
                contract: Felt::wrap(f.refused.contract),
                class_hash: Felt::wrap(f.refused.class_hash),
                selector: Felt::wrap(f.refused.selector),
            }),
            cell: f.cell,
            value: Felt::wrap(f.value),
            accesses: Vec::new(),
        }
    }

    /// `Host::storage` for `host.storage`.
    fn method(&self) -> String {
        let field = self.field.unwrap_or("host");
        field.replacen("host.", "Host::", 1)
    }
}

impl fmt::Display for Failure {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match (self.reason, self.fault, &self.refused) {
            (Reason::NoCallback, ..) => write!(
                f,
                "the contract needs `{}`, which the host does not have",
                self.method()
            )?,
            (Reason::Limit, ..) => match self.field {
                Some(name) => write!(f, "the call needs more than the `{name}` of this worker")?,
                None => f.write_str("there is not enough memory")?,
            },
            (Reason::HostCannot, ..) => write!(f, "`{}` said so", self.method())?,
            (Reason::Vm, Some(fault), _) => write!(f, "a Cairo instruction failed ({fault})")?,
            (Reason::NoContract, _, Some(to)) => {
                write!(f, "nothing is deployed at {}", to.contract)?
            }
            (Reason::NoClass, ..) => write!(f, "the class {} is not declared", self.value)?,
            (Reason::AddressTaken, _, Some(to)) => {
                write!(f, "Deploy would use {}, which has a contract", to.contract)?
            }
            (reason, ..) => write!(f, "{reason}")?,
        }
        if let Some(name) = self.syscall {
            match Syscall::from_selector(name) {
                Some(syscall) => write!(f, ", in {syscall}")?,
                None => write!(f, ", in the syscall {name}")?,
            }
        }
        match &self.place {
            Some(at) => write!(
                f,
                ", at pc {} of contract {} (call {})",
                at.pc, at.contract, at.call
            ),
            None => Ok(()),
        }
    }
}

macro_rules! numbered {
    ($(#[$about:meta])* $name:ident: $($(#[$item:meta])* $variant:ident = $number:ident, $text:literal;)*) => {
        $(#[$about])*
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        #[non_exhaustive]
        pub enum $name {
            $($(#[$item])* #[doc = $text] $variant,)*
        }

        impl $name {
            fn known(number: std::ffi::c_int) -> Option<$name> {
                Some(match number {
                    $(raw::$number => $name::$variant,)*
                    _ => return None,
                })
            }
        }

        impl fmt::Display for $name {
            fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str(match self {
                    $($name::$variant => $text,)*
                })
            }
        }
    };
}

numbered! {
    /// What stopped a call.
    Reason:
    // A protocol rule ended the transaction.
    Vm = CVM_WHY_VM, "a Cairo instruction failed";
    Steps = CVM_WHY_STEPS, "the calls metered by steps used up `steps`";
    Depth = CVM_WHY_DEPTH, "the calls are nested deeper than `rules.max_depth`";
    Argument = CVM_WHY_ARGUMENT, "a contract made a syscall with malformed arguments";
    Event = CVM_WHY_EVENT, "an event is too large, or there are too many";
    NoContract = CVM_WHY_NO_CONTRACT, "a contract called an address where nothing is deployed";
    NoClass = CVM_WHY_NO_CLASS, "the class is not declared";
    AddressTaken = CVM_WHY_ADDRESS_TAKEN, "Deploy would use an address that has a contract";
    Constructor = CVM_WHY_CONSTRUCTOR, "a constructor failed, or there is none to take the arguments";
    Validate = CVM_WHY_VALIDATE, "a contract made a syscall that is forbidden while validating";
    // No verdict.
    Limit = CVM_WHY_LIMIT, "the call needs more than the `Limits` of this worker, or memory ran out";
    NoCallback = CVM_WHY_NO_CALLBACK, "the contract needs an answer that the host does not have";
    HostCannot = CVM_WHY_HOST_CANNOT, "the host said that the library must not decide this call";
    Syscall = CVM_WHY_SYSCALL, "the rules have no price for this syscall, or it is unknown";
    Hint = CVM_WHY_HINT, "the library cannot serve a hint or builtin of this class";
    Seed = CVM_WHY_SEED, "the contract needs a random point, but `seed` is `None` or zero";
    Return = CVM_WHY_RETURN, "the program did not return, count gas or keep to its own memory the way compiled contracts do";
    Price = CVM_WHY_PRICE, "the class needs a builtin price that `rules.builtins` does not have";
    NoBlock = CVM_WHY_NO_BLOCK, "the contract asks about its block, but `block` is `None` or has number 0";
    NoTx = CVM_WHY_NO_TX, "the contract asks about its transaction, but `tx` is `None`";
    NoGas = CVM_WHY_NO_GAS, "`gas` is zero";
    NoSteps = CVM_WHY_NO_STEPS, "a class metered by steps was called, but `steps` is `None` or zero";
    NoSelector = CVM_WHY_NO_SELECTOR, "`selector` is zero";
    // The host failed.
    HostFail = CVM_WHY_HOST_FAIL, "the host failed, or gave an answer out of range";
}

impl Reason {
    fn read(number: raw::CvmReason) -> Reason {
        // This crate compiles the library itself, and a test compares the numbers.
        Reason::known(number).expect("a reason of this version of the library")
    }
}

numbered! {
    /// How a Cairo instruction or hint failed.
    Fault:
    Instruction = CVM_INSTRUCTION, "no valid instruction";
    Operand = CVM_OPERAND, "an operand of the wrong kind";
    Address = CVM_ADDRESS, "an address out of range";
    Missing = CVM_MISSING, "a cell that was never written";
    Conflict = CVM_CONFLICT, "a cell that already has another value";
    Assert = CVM_ASSERT, "an assertion does not hold";
    Math = CVM_MATH, "a division by zero or the like";
    Extension = CVM_EXTENSION, "an instruction that contracts do not have";
    Limit = CVM_LIMIT, "a limit of this library";
    Builtin = CVM_BUILTIN, "a builtin rejects its input";
    Hint = CVM_HINT, "a hint cannot be served";
    Identity = CVM_IDENTITY, "another program than was compiled";
}

impl Fault {
    fn read(number: raw::CvmError) -> Option<Fault> {
        Fault::known(number)
    }
}
