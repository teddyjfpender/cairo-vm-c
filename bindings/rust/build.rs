use std::{
    env,
    fmt::Write,
    fs,
    path::{Path, PathBuf},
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
    let root = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let lib = root.join("build/libcvm.a");
    println!("cargo:rerun-if-changed={}", lib.display());
    println!("cargo:rerun-if-changed={}", root.join("include").display());
    assert!(
        lib.is_file(),
        "run make build/libcvm.a in {}",
        root.display()
    );
    // Link from a directory without libcvm.so. Apple's linker would take the
    // shared library beside the archive, which has no usable install name.
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::copy(&lib, out.join("libcvm.a")).unwrap();
    fs::write(out.join("hint_kinds.rs"), hint_kinds(&root)).unwrap();
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=cvm");
}
