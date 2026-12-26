// Optional public-verification driver for tests/ecdsa.py --rust.
// After building bench/rust, compile against starknet-crypto 0.8.0:
// rustc --edition=2021 -L dependency="$deps" --extern \
//   starknet_crypto="$(echo "$deps"/libstarknet_crypto-*.rlib)" tests/verify.rs
use starknet_crypto::{verify, Felt};
use std::io::{self, BufRead};

fn main() {
    for line in io::stdin().lock().lines() {
        let row: Vec<_> = line.unwrap().split_ascii_whitespace()
            .map(|s| Felt::from_hex(s).unwrap()).collect();
        let valid = verify(&row[0], &row[1], &row[2], &row[3]).unwrap_or(false);
        println!("{}", valid as u8);
    }
}
