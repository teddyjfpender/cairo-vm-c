fn main() {
    println!("cargo:rerun-if-env-changed=CVM_BUILD");
    let dir = std::env::var("CVM_BUILD").expect("set CVM_BUILD as in README.md");
    for name in ["probe.o", "opcode.o", "libcvm.a"] {
        println!("cargo:rerun-if-changed={dir}/{name}");
        println!("cargo:rustc-link-arg={dir}/{name}");
    }
}
