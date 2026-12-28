//! Classes for the executor. The safe types of cairo-vm-c do not give out the
//! pointers that the C interface takes, so these are thin owners over its raw ones.
use crate::{ClassError, Entry, Felt};
use cairo_vm_c::raw;
use std::{ffi::CStr, marker::PhantomData, ptr};

// A mixed ABI is unsafe even for clients that never load Cairo 0.
const _: () = assert!(
    raw::CVM_ABI_VERSION == if cfg!(cvm_abi_3) { 0x30000 } else { 0x20000 },
    "CAIRO_VM_C and Cargo's cairo-vm-c dependency must have the same ABI"
);

/// Tables that all classes and executions share.
#[derive(Debug)]
pub struct Engine(*mut raw::CvmEngine);
/// A compiled class. It never changes, and borrows its engine.
#[derive(Debug)]
pub struct Class<'a> {
    raw: *mut raw::CvmClass,
    engine: PhantomData<&'a Engine>,
}

// SAFETY: the library writes to neither between creation and destruction. Its own
// Rust types have the same promise.
unsafe impl Send for Engine {}
unsafe impl Sync for Engine {}
unsafe impl Send for Class<'_> {}
unsafe impl Sync for Class<'_> {}

impl Drop for Engine {
    fn drop(&mut self) {
        // SAFETY: made by cvm_engine_create. Its classes borrow it, so none is left.
        unsafe { raw::cvm_engine_destroy(self.0) }
    }
}

impl Drop for Class<'_> {
    fn drop(&mut self) {
        // SAFETY: made by cvm_class_compile or cvm_legacy_compile. An execution borrows its classes.
        unsafe { raw::cvm_class_destroy(self.raw) }
    }
}

fn refused(what: &'static str, reason: &str) -> ClassError {
    ClassError::Refused {
        what,
        pc: 0,
        name: None,
        reason: reason.into(),
    }
}

/// The table that C reads.
pub(crate) fn entries(list: &[Entry]) -> Result<Vec<raw::CvmEntry>, ClassError> {
    list.iter()
        .map(|entry| {
            let mut out = raw::CvmEntry {
                selector: raw::Felt {
                    limb: entry.selector.limbs(),
                },
                kind: entry.kind as u64,
                pc: entry.pc,
                count: entry.builtins.len() as u64,
                builtins: [raw::CVM_NONE; raw::CVM_ENTRY_BUILTINS],
            };
            if entry.builtins.len() > out.builtins.len() {
                return Err(refused("entry", "it has too many builtins"));
            }
            for (out, builtin) in out.builtins.iter_mut().zip(&entry.builtins) {
                *out = *builtin as raw::CvmBuiltin;
            }
            Ok(out)
        })
        .collect()
}

impl Engine {
    /// Fails only without memory.
    pub fn new() -> Option<Engine> {
        let mut out = ptr::null_mut();
        // SAFETY: room for the result.
        let made = unsafe {
            raw::cvm_engine_create(raw::CVM_ABI_VERSION, raw::CVM_ENGINE_TABLES, &mut out)
        };
        (made == raw::CVM_OK).then_some(Engine(out))
    }

    pub(crate) fn pointer(&self) -> *const raw::CvmEngine {
        self.0
    }

    /// The hints are in order of `pc`.
    pub fn compile(
        &self,
        words: &[Felt],
        hints: &[raw::CvmHint],
        entries: &[Entry],
    ) -> Result<Class<'_>, ClassError> {
        let table = self::entries(entries)?;
        let (mut out, mut wrong) = (ptr::null_mut(), raw::CvmClassError::default());
        // SAFETY: slices with their lengths, and room for both answers. Felt has the
        // layout of raw::Felt: both are four limbs.
        let made = unsafe {
            raw::cvm_class_compile(
                self.0,
                words.as_ptr().cast(),
                words.len(),
                hints.as_ptr(),
                hints.len(),
                table.as_ptr(),
                table.len(),
                &mut out,
                &mut wrong,
            )
        };
        self.assembled(made, out, wrong)
    }

    #[cfg(feature = "casm")]
    pub(crate) fn compile_legacy(
        &self,
        words: &[Felt],
        hints: &[raw::CvmLegacyHint],
        table: &[raw::CvmEntry],
        #[cfg(cvm_abi_3)] messages: &[raw::CvmLegacyMessage],
    ) -> Result<Class<'_>, ClassError> {
        let (mut out, mut wrong) = (ptr::null_mut(), raw::CvmClassError::default());
        // SAFETY: the C compiler copies all inputs. An empty slice is never read.
        let made = unsafe {
            raw::cvm_legacy_compile(
                self.0,
                words.as_ptr().cast(),
                words.len(),
                hints.as_ptr(),
                hints.len(),
                table.as_ptr(),
                table.len(),
                #[cfg(cvm_abi_3)]
                messages.as_ptr(),
                #[cfg(cvm_abi_3)]
                messages.len(),
                &mut out,
                &mut wrong,
            )
        };
        self.assembled(made, out, wrong)
    }

    fn assembled(
        &self,
        made: raw::CvmError,
        out: *mut raw::CvmClass,
        wrong: raw::CvmClassError,
    ) -> Result<Class<'_>, ClassError> {
        if made != raw::CVM_OK {
            // SAFETY: the library sets each to NULL or to a constant text.
            let [what, name, reason] = [wrong.what, wrong.name, wrong.reason]
                .map(|s| (!s.is_null()).then(|| unsafe { CStr::from_ptr(s) }.to_str().unwrap()));
            return Err(ClassError::Refused {
                what: what.unwrap_or("class"),
                pc: wrong.pc,
                name: name.map(String::from),
                reason: reason.unwrap_or("there is no memory for it").into(),
            });
        }
        Ok(Class {
            raw: out,
            engine: PhantomData,
        })
    }
}

impl Class<'_> {
    /// Whether this image uses the Cairo 0 calling convention.
    pub fn is_legacy(&self) -> bool {
        // SAFETY: this class owns a live handle.
        unsafe { raw::cvm_class_legacy(self.raw) != 0 }
    }

    pub(crate) fn pointer(&self) -> *const raw::CvmClass {
        self.raw
    }
}
