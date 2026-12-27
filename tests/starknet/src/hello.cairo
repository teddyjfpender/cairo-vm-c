//! The smallest contract that is of any use: the quick start of the README.
#[starknet::contract]
mod Hello {
    #[storage]
    struct Storage {}

    #[external(v0)]
    fn add(self: @ContractState, a: felt252, b: felt252) -> felt252 {
        a + b
    }
}
