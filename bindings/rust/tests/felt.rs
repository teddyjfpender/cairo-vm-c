//! Felts in every form that a program can have them.
use cairo_vm_c::Felt;

#[test]
fn numbers_and_texts() {
    let prime = "0x800000000000011000000000000000000000000000000000000000000000001";
    let highest = "0x800000000000011000000000000000000000000000000000000000000000000";
    let most: Felt = highest.parse().unwrap();
    assert_eq!(most.to_string(), highest);
    assert_eq!(most, Felt::from(-1));
    assert_eq!(
        Felt::from(-3).limbs(),
        [u64::MAX - 1, u64::MAX, u64::MAX, 0x0800_0000_0000_0010]
    );
    for wrong in [prime, "", "0x", "-1", "0xg", "1\0", " 1"] {
        assert!(wrong.parse::<Felt>().is_err(), "{wrong:?}");
    }
    assert_eq!("10".parse(), Ok(Felt::from(10)));
    assert_eq!(
        format!("{0} {0:x} {0:#06x} {1}", Felt::from(255), Felt::ZERO),
        "0xff ff 0x00ff 0x0"
    );
    assert_eq!(Felt::from_bytes_be(&most.to_bytes_be()), Some(most));
    assert_eq!(Felt::from_bytes_be(&[255; 32]), None);
    assert_eq!(Felt::from_limbs([1, 0, 0, 0x0800_0000_0000_0011]), None);
    assert_eq!(Felt::from(u128::MAX).to_u128(), Some(u128::MAX));
    assert_eq!(most.to_u128(), None);
    assert!(Felt::from(u64::MAX) < Felt::from(1_u128 << 64));
}

#[test]
fn short_strings() {
    let text = Felt::short_string("SN_MAIN");
    assert_eq!(text.to_string(), "0x534e5f4d41494e");
    assert_eq!(text.as_text().as_deref(), Some("SN_MAIN"));
    let long = "a text of exactly 31 characters";
    assert_eq!(Felt::short_string(long).as_text().as_deref(), Some(long));
    assert_eq!(Felt::from(7).as_text(), None);
    assert_eq!(Felt::ZERO.as_text(), None);
    let too_long = format!("{long}!");
    assert!(std::panic::catch_unwind(|| Felt::short_string(&too_long)).is_err());
}

/// The selectors are those of the compiled classes in this repository, and the
/// hash is the first test vector of StarkWare's implementation.
#[test]
fn hashes() {
    for (name, selector) in [
        (
            "transfer",
            "0x83afd3f4caedc6eebf44246fe54e38c95e3179a5ec9ea81740eca5b482d12e",
        ),
        (
            "__execute__",
            "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad",
        ),
        (
            "__validate__",
            "0x162da33a4585851fe8d3af3c2a9c60b557814e221e0d4f30ff0b2189d9c7775",
        ),
    ] {
        assert_eq!(Felt::selector(name).to_string(), selector);
    }
    // One block of Keccak has 136 bytes: around that, the padding differs. These come
    // from a Keccak in Python that gives the same SHA3 as hashlib.
    for (n, selector) in [
        (
            134,
            "0x1de5653994e2fa6729d329b65b5f332dee942a7ea54515e173824c232a4ff91",
        ),
        (
            135,
            "0x367dc248bbd832f4e3e69dfaac2f92638bd0bbd18f2912ba4ef454919cf446",
        ),
        (
            136,
            "0x2c4d403279fe3e0af03729caada8374b5ca54d8065329a3ebcaeb4b60aa386e",
        ),
        (
            137,
            "0x69f639c7046b4929fc92a4d988a8b22c55fbadb802c0c66ebcd484f1915f39",
        ),
    ] {
        assert_eq!(Felt::selector(&"a".repeat(n)).to_string(), selector);
    }
    let [a, b, hash] = [
        "0x3d937c035c878245caf64531a5756109c53068da139362728feb561405371cb",
        "0x208a0a10250e382e1e4bbe2880906c2791bf6275695e02fbbc6aeff9cd8b31a",
        "0x30e480bed5fe53fa909cc0f8c4d99b8f9f2c016be4c41e13a4848797979c662",
    ]
    .map(|x| x.parse::<Felt>().unwrap());
    assert_eq!(Felt::pedersen(a, b), hash);
}
