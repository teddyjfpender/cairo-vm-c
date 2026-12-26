use std::{env, fs, path::PathBuf};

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
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=cvm");
}
