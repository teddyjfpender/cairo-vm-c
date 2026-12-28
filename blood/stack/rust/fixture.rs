use starknet_types_core::felt::Felt;

pub fn vector(name: &str) -> Felt {
    let prefix = format!("#define {name} \"");
    let value = include_str!("../../../blockifier/signed/vectors.h")
        .lines()
        .find_map(|line| line.strip_prefix(&prefix))
        .unwrap();
    Felt::from_hex(value.strip_suffix('"').unwrap()).unwrap()
}
