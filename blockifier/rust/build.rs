//! Compiles the C files of the executor. cairo-vm-c compiles and links itself, so
//! CAIRO_VM_C must select the same checkout as Cargo's cairo-vm-c dependency.
//! See perseverance.md for the path override. OpenSSL comes from pkg-config.
use std::{env, path::PathBuf, process::Command};

const FILES: [&str; 10] = [
    "bouncer",
    "call",
    "candidate",
    "crypto",
    "execute",
    "fee",
    "permute",
    "parallel",
    "state",
    "tx",
];

fn pkg_config(option: &str) -> Vec<String> {
    let out = Command::new("pkg-config")
        .args([option, "libcrypto"])
        .output();
    match out {
        Ok(out) if out.status.success() => String::from_utf8_lossy(&out.stdout)
            .split_whitespace()
            .map(|flag| flag[2..].to_string())
            .collect(),
        _ => Vec::new(),
    }
}

fn main() {
    let here = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let own = here.join("..");
    println!("cargo:rerun-if-env-changed=CAIRO_VM_C");
    println!("cargo:rerun-if-env-changed=PKG_CONFIG_PATH");
    let vm = env::var_os("CAIRO_VM_C").map_or(here.join("../.."), PathBuf::from);
    // ABI 3 extends both CvmCall and the arguments of cvm_legacy_compile.
    // Guard against a header override without the matching Rust binding.
    let header = vm.join("include/engine.h");
    println!("cargo:rerun-if-changed={}", vm.join("include").display());
    println!("cargo:rustc-check-cfg=cfg(cvm_abi_3)");
    let contents = std::fs::read_to_string(&header).expect("read Cairo VM header");
    match contents
        .lines()
        .find_map(|line| line.strip_prefix("#define CVM_ABI_VERSION "))
    {
        Some("0x20000UL") => {}
        Some("0x30000UL") => println!("cargo:rustc-cfg=cvm_abi_3"),
        _ => panic!("unknown CVM_ABI_VERSION in {}", header.display()),
    }
    let mut build = cc::Build::new();
    for name in FILES {
        build.file(own.join(name).with_extension("c"));
    }
    for entry in own.read_dir().unwrap() {
        let path = entry.unwrap().path();
        if path.extension().is_some_and(|x| x == "c" || x == "h") {
            println!("cargo:rerun-if-changed={}", path.display());
        }
    }
    let revert = vm.join("examples/revert_text.c");
    println!("cargo:rerun-if-changed={}", revert.display());
    println!(
        "cargo:rerun-if-changed={}",
        vm.join("examples/revert_text.h").display()
    );
    build
        .file(revert)
        .define("revert_text", "bf_revert_text")
        .define("validation_text", "bf_validation_text");
    build
        .include(&own)
        .include(vm.join("include"))
        .includes(pkg_config("--cflags-only-I"))
        .std("c89")
        .opt_level(3)
        .warnings(false)
        .compile("blockifier");
    for path in pkg_config("--libs-only-L") {
        println!("cargo:rustc-link-search=native={path}");
    }
    println!("cargo:rustc-link-lib=crypto");
    println!("cargo:rustc-link-lib=pthread");
}
