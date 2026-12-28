//! Compiles the C files of this repository, so that nobody has to run make first.
use std::{
    env,
    fmt::Write,
    fs,
    path::{Path, PathBuf},
    process::exit,
};

/// A constant for each row of the table of hints, and a list of all for the test.
fn hint_kinds(root: &Path) -> String {
    let table = fs::read_to_string(root.join("include/hint.def")).unwrap();
    let (mut constants, mut list) = (String::new(), String::new());
    for line in table.lines() {
        let row = line
            .strip_prefix("CVM_ROW(")
            .or(line.strip_prefix("CVM_REFUSE("));
        let Some(row) = row else { continue };
        let mut fields = row.split(',').map(str::trim);
        let (number, kind) = (fields.next().unwrap(), fields.next().unwrap());
        writeln!(constants, "pub const {kind}: CvmHintKind = {number};").unwrap();
        write!(list, "(\"{kind}\", {number}), ").unwrap();
    }
    format!("{constants}pub const HINT_KINDS: &[(&str, u64)] = &[{list}];\n")
}

fn main() {
    let of_target = |name: &str| env::var(name).unwrap_or_default();
    if of_target("CARGO_CFG_TARGET_POINTER_WIDTH") != "64"
        || of_target("CARGO_CFG_TARGET_FAMILY") != "unix"
    {
        eprintln!(
            "cairo-vm-c needs a 64-bit Unix target, such as Linux or macOS, not {}",
            of_target("TARGET")
        );
        exit(1);
    }
    let root = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let mut files: Vec<PathBuf> = fs::read_dir(root.join("src"))
        .expect("the C files are in src/ of the same repository: add this crate by Git or by path")
        .map(|file| file.unwrap().path())
        .filter(|file| file.extension().is_some_and(|x| x == "c"))
        .collect();
    files.push(root.join("examples/revert_text.c"));
    files.sort();
    for used in [
        "src",
        "include",
        "examples/revert_text.c",
        "examples/revert_text.h",
    ] {
        println!("cargo:rerun-if-changed={}", root.join(used).display());
    }
    let mut build = cc::Build::new();
    // Respect Cargo's target, including cross builds. Only enable a native
    // kernel when the corresponding features are required by the Rust
    // binary as well. A generic x86-64 build keeps the C fallback.
    if of_target("CARGO_CFG_TARGET_ARCH") == "x86_64" {
        if of_target("CARGO_CFG_TARGET_OS") == "linux" {
            // Keep the generic ABI. Only the isolated Poseidon routines
            // use IFMA, and only after a runtime CPU/OS feature check.
            build.define("CVM_DISPATCH_IFMA", None);
        }
        let features = of_target("CARGO_CFG_TARGET_FEATURE");
        let has = |name| features.split(',').any(|f| f == name);
        if has("adx") && has("bmi2") {
            build.flag_if_supported("-madx").flag_if_supported("-mbmi2");
        }
        if has("avx2") {
            build.flag_if_supported("-mavx2");
        }
    }
    build
        .files(files)
        .include(root.join("include"))
        .std("c89")
        // The compilers of these targets all have 128-bit integers. Hashes and
        // signatures are faster with them, and all results are the same.
        .define("CVM_USE_INT128", None)
        // Also in the dev profile, where a VM would be of little use otherwise.
        .opt_level(3)
        .warnings(false)
        .compile("cvm");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::write(out.join("hint_kinds.rs"), hint_kinds(&root)).unwrap();
}
