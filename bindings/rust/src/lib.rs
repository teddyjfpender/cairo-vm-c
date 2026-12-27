//! The Cairo VM in C, embedded in Rust.
//!
//! [`raw`] is embedding interface 2 exactly as C sees it. `docs/host.md` in the
//! repository explains it, with the rules for callbacks and every status.
#[cfg(feature = "casm")]
pub mod casm;
pub mod raw;
