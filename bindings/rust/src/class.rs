use crate::{raw, Builtin, Error, Felt, Kind};
use std::{
    ffi::{c_char, CStr},
    fmt, ptr,
    sync::Arc,
};

/// Tables that every class and worker shares. One per program: creating it takes
/// some milliseconds. A clone is another handle to the same engine.
#[derive(Clone)]
pub struct Engine(Arc<EngineBox>);

struct EngineBox(*mut raw::CvmEngine);

// SAFETY: the library writes to an engine only in cvm_engine_create and
// cvm_engine_destroy, and has no writable static data. Every other function takes
// it as a pointer to const, no C file casts a const away (the Makefile has
// -Wcast-qual) and CI runs shared classes under ThreadSanitizer. `Drop` runs when
// the last handle is gone, and free() may be called from any thread.
unsafe impl Send for EngineBox {}
// SAFETY: as above.
unsafe impl Sync for EngineBox {}

impl Drop for EngineBox {
    fn drop(&mut self) {
        // SAFETY: made by cvm_engine_create. Classes and workers hold a handle to
        // the engine, so none of them is left.
        unsafe { raw::cvm_engine_destroy(self.0) }
    }
}

impl Engine {
    /// Fails only without memory.
    pub fn new() -> Result<Engine, Error> {
        let mut out = ptr::null_mut();
        // SAFETY: room for the result.
        let made = unsafe {
            raw::cvm_engine_create(raw::CVM_ABI_VERSION, raw::CVM_ENGINE_TABLES, &mut out)
        };
        match made {
            raw::CVM_OK => Ok(Engine(Arc::new(EngineBox(out)))),
            _ => Err(Error::OutOfMemory),
        }
    }

    pub(crate) fn pointer(&self) -> *const raw::CvmEngine {
        self.0 .0
    }

    pub(crate) fn same(&self, other: &Engine) -> bool {
        Arc::ptr_eq(&self.0, &other.0)
    }
}

impl fmt::Debug for Engine {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("Engine")
    }
}

/// A compiled contract class, ready to run on any worker of its engine.
///
/// It never changes. A clone is another handle to the same class, and all threads
/// may use it at once, so keep the classes of a node in one shared map. A class
/// keeps its engine alive.
#[derive(Clone)]
pub struct Class(Arc<ClassBox>);

struct ClassBox {
    raw: *mut raw::CvmClass,
    engine: Engine, // dropped after the class
}

// SAFETY: as for the engine: nothing writes to a class between cvm_class_compile
// and cvm_class_destroy.
unsafe impl Send for ClassBox {}
// SAFETY: as above.
unsafe impl Sync for ClassBox {}

impl Drop for ClassBox {
    fn drop(&mut self) {
        // SAFETY: made by cvm_class_compile. A running call holds a handle to each
        // of its classes, so none uses this one.
        unsafe { raw::cvm_class_destroy(self.raw) }
    }
}

/// An entry point of a class.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub kind: Kind,
    pub selector: Felt,
    /// Its place in the code.
    pub pc: u64,
    /// In the order of the CASM file.
    pub builtins: Vec<Builtin>,
}

impl Class {
    /// Compile a class from the JSON that a Cairo compiler writes for it: the file
    /// `*.compiled_contract_class.json` of Scarb, with `casm = true`. The library
    /// does not compute the class hash: check that the file is authentic.
    #[cfg(feature = "casm")]
    pub fn from_casm(engine: &Engine, json: impl AsRef<[u8]>) -> Result<Class, ClassError> {
        let casm = crate::casm::read(json.as_ref())?;
        Class::new(engine, &casm.code, &casm.hints, &casm.entries)
    }

    /// Compile a class from its parts. The hints are in order of `pc`.
    pub fn new(
        engine: &Engine,
        code: &[Felt],
        hints: &[raw::CvmHint],
        entries: &[Entry],
    ) -> Result<Class, ClassError> {
        let mut table = Vec::with_capacity(entries.len());
        for entry in entries {
            let mut out = raw::CvmEntry {
                selector: entry.selector.raw(),
                kind: entry.kind as u64,
                pc: entry.pc,
                count: entry.builtins.len() as u64,
                builtins: [raw::CVM_NONE; raw::CVM_ENTRY_BUILTINS],
            };
            if entry.builtins.len() > out.builtins.len() {
                return Err(ClassError::Refused {
                    what: "entry",
                    pc: entry.pc,
                    name: None,
                    reason: "it has too many builtins".into(),
                });
            }
            for (out, builtin) in out.builtins.iter_mut().zip(&entry.builtins) {
                *out = *builtin as raw::CvmBuiltin;
            }
            table.push(out);
        }
        let (mut out, mut wrong) = (ptr::null_mut(), raw::CvmClassError::default());
        // SAFETY: slices with their lengths, and room for both answers.
        let made = unsafe {
            raw::cvm_class_compile(
                engine.pointer(),
                Felt::pointer(code),
                code.len(),
                hints.as_ptr(),
                hints.len(),
                table.as_ptr(),
                table.len(),
                &mut out,
                &mut wrong,
            )
        };
        if made != raw::CVM_OK {
            // SAFETY: the library sets each to NULL or to a constant.
            let [what, name, reason] =
                [wrong.what, wrong.name, wrong.reason].map(|s| unsafe { text(s) });
            return Err(ClassError::Refused {
                what: what.unwrap_or("class"),
                pc: wrong.pc,
                name: name.map(String::from),
                reason: reason.unwrap_or("there is no memory for it").into(),
            });
        }
        Ok(Class(Arc::new(ClassBox {
            raw: out,
            engine: engine.clone(),
        })))
    }

    pub fn engine(&self) -> &Engine {
        &self.0.engine
    }

    pub(crate) fn pointer(&self) -> *const raw::CvmClass {
        self.0.raw
    }
}

impl fmt::Debug for Class {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Class({:p})", self.0.raw)
    }
}

/// A text of the library.
///
/// SAFETY: `s` is NULL or a constant of the library, as all its texts are.
pub(crate) unsafe fn text(s: *const c_char) -> Option<&'static str> {
    // SAFETY: not NULL, and a constant lives as long as the program.
    (!s.is_null()).then(|| unsafe { CStr::from_ptr(s) }.to_str().unwrap())
}

/// Why a class does not load.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum ClassError {
    /// The text is no CASM file. Give the output of a Cairo compiler.
    NotCasm(String),
    /// The library cannot run this class: use your other VM for it. It says so
    /// here and never in the middle of a call.
    Refused {
        /// `code`, `entry`, `hint` or `class`.
        what: &'static str,
        /// Its place in the code.
        pc: u64,
        /// The name of a hint.
        name: Option<String>,
        reason: String,
    },
}

impl fmt::Display for ClassError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            ClassError::NotCasm(why) => write!(f, "this is no compiled class (CASM JSON): {why}"),
            ClassError::Refused {
                what: "class",
                reason,
                ..
            } => write!(f, "the class cannot load: {reason}"),
            ClassError::Refused {
                what,
                pc,
                name,
                reason,
            } => {
                let name = name.as_deref().unwrap_or("");
                let space = if name.is_empty() { "" } else { " " };
                write!(
                    f,
                    "the class cannot load: {what}{space}{name} at pc {pc}: {reason}"
                )
            }
        }
    }
}

impl std::error::Error for ClassError {}
