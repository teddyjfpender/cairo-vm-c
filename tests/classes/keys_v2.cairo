// The contract of keys_v0.cairo for Cairo 2.
#[starknet::contract]
mod Keys {
    use core::dict::{Felt252Dict, Felt252DictTrait};
    use core::traits::Default;

    #[storage]
    struct Storage {}

    #[external(v0)]
    fn count(self: @ContractState, a: felt252, b: felt252, c: felt252) -> felt252 {
        let mut dict: Felt252Dict<felt252> = Default::default();
        let unknown = dict.get(a);
        dict.insert(a, 1);
        let old = dict.get(b);
        dict.insert(b, old + 10);
        let old = dict.get(c);
        dict.insert(c, old + 100);
        let old = dict.get(a);
        dict.insert(a, old + 1000);
        let old = dict.get(b);
        dict.insert(b, old + 10000);
        let sum = dict.get(a) + dict.get(b) * 1000000 + dict.get(c) * 1000000000000;
        dict.squash();
        sum + unknown
    }

    #[external(v0)]
    fn pair(self: @ContractState, a: felt252, b: felt252) {
        let mut dict: Felt252Dict<felt252> = Default::default();
        dict.insert(a, 1);
        dict.insert(b, 2);
        dict.squash();
    }
}
