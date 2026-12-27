//! A table of rules for the tests: the limits of Starknet 0.14.4, and one price
//! for every syscall. A program would take all prices of its protocol version.
use cairo_vm_c::raw::*;

pub fn prices() -> [CvmPrice; CVM_SYS_COUNT] {
    let mut prices = [CvmPrice {
        base: 24_070,
        item: 0,
    }; CVM_SYS_COUNT];
    for sys in [
        CVM_SYS_DEPLOY,
        CVM_SYS_KECCAK,
        CVM_SYS_META_TX_V0,
        CVM_SYS_SEND_MESSAGE_TO_L1,
    ] {
        prices[sys].item = 600;
    }
    prices
}

pub fn rules(prices: &[CvmPrice; CVM_SYS_COUNT]) -> CvmRules {
    CvmRules {
        syscalls: prices.as_ptr(),
        syscall_count: prices.len(),
        syscall_prepaid: 10_000,
        entry: 10_000,
        steps_call_gas: 10_000_000_000,
        builtins: CvmBuiltinPrices {
            pedersen: 4050,
            bitwise: 583,
            ec_op: 4085,
            poseidon: 491,
            add_mod: 230,
            mul_mod: 604,
            blake: 3334,
        },
        max_depth: 50,
        max_event_keys: 50,
        max_event_data: 300,
        max_events: 3000,
        block_hash_lag: 10,
        validate_block_unit: 100,
        validate_time_unit: 3600,
        call_execute: CVM_FORBIDDEN,
        validate_deploy: CVM_FORBIDDEN,
        any_l1_address: CVM_FORBIDDEN,
    }
}
