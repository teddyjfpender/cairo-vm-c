use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("..");
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    for file in fs::read_dir(&root).unwrap() {
        let path = file.unwrap().path();
        if path.extension().is_some_and(|ext| ext == "blood") {
            println!("cargo:rerun-if-changed={}", path.display());
        }
    }
    for key in ["BLOOD", "BLOOD_CPU", "BLOOD_MACOSX_SDK"] {
        println!("cargo:rerun-if-env-changed={key}");
    }
    let status = Command::new(env::var_os("BLOOD").unwrap_or_else(|| "blood".into()))
        .current_dir(root)
        .args([
            "build",
            "--release",
            "--opt",
            "3",
            "--emit",
            "staticlib",
            "--rt-prefix",
            "cairo_blood_rt",
            "--emit-header",
        ])
        .arg(out.join("cairo_blood.h"))
        .arg("-o")
        .arg(out.join("libcairo_blood.a"))
        .status()
        .expect("install Blood 0.0.25 on PATH or set BLOOD to the compiler");
    assert!(status.success(), "Blood static library build failed");
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=cairo_blood");
}
