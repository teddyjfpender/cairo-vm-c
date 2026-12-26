//! The contract behind `make bench`. Written for this repository: one entry
//! point for each kind of work, and no syscall except in `transfer`.
use starknet::ContractAddress;

#[starknet::interface]
trait IBench<T> {
    /// Checked u64 and u256 arithmetic with field additions. No storage.
    fn arithmetic(self: @T, rounds: u32) -> felt252;
    /// A Pedersen chain and a Poseidon chain, `rounds` hashes each.
    fn hashes(self: @T, rounds: u32) -> felt252;
    /// `rounds` reads and writes over 32 keys of a Felt252Dict, then its squash.
    fn dictionary(self: @T, rounds: u32) -> felt252;
    /// One ECDSA check on the Stark curve, as an account makes it.
    fn signature(self: @T, hash: felt252, key: felt252, r: felt252, s: felt252) -> bool;
    /// A token transfer: two balances read and written, and one event.
    fn transfer(ref self: T, recipient: ContractAddress, amount: u256) -> bool;
}

#[starknet::contract]
mod Bench {
    use core::dict::Felt252Dict;
    use core::ecdsa::check_ecdsa_signature;
    use core::pedersen::pedersen;
    use core::poseidon::hades_permutation;
    use starknet::storage::{
        Map, StorageMapReadAccess, StorageMapWriteAccess,
    };
    use starknet::{ContractAddress, get_caller_address};

    #[storage]
    struct Storage {
        balances: Map<ContractAddress, u256>,
    }

    #[event]
    #[derive(Drop, starknet::Event)]
    enum Event {
        Transfer: Transfer,
    }

    #[derive(Drop, starknet::Event)]
    struct Transfer {
        #[key]
        from: ContractAddress,
        #[key]
        to: ContractAddress,
        value: u256,
    }

    #[abi(embed_v0)]
    impl BenchImpl of super::IBench<ContractState> {
        fn arithmetic(self: @ContractState, rounds: u32) -> felt252 {
            let mut sum: felt252 = 0;
            let mut small: u64 = 1;
            let mut wide: u256 = 1;
            for i in 0..rounds {
                small = (small * 6364136 + i.into()) % 1000003;
                wide = (wide * small.into() + 7) % 0xffffffffffffffffffffffffffffff61;
                sum += small.into() * 3 + wide.low.into();
            }
            sum
        }

        fn hashes(self: @ContractState, rounds: u32) -> felt252 {
            let mut left: felt252 = 1;
            let mut right: felt252 = 2;
            for _ in 0..rounds {
                left = pedersen(left, right);
                let (next, _, _) = hades_permutation(left, right, 2);
                right = next;
            }
            left + right
        }

        fn dictionary(self: @ContractState, rounds: u32) -> felt252 {
            let mut values: Felt252Dict<u64> = Default::default();
            let mut sum: felt252 = 0;
            for i in 0..rounds {
                let key: felt252 = (i * 7 % 32).into();
                let value = values.get(key) + i.into();
                values.insert(key, value);
                sum += value.into();
            }
            sum
        }

        fn signature(
            self: @ContractState, hash: felt252, key: felt252, r: felt252, s: felt252,
        ) -> bool {
            check_ecdsa_signature(hash, key, r, s)
        }

        fn transfer(ref self: ContractState, recipient: ContractAddress, amount: u256) -> bool {
            let sender = get_caller_address();
            let balance = self.balances.read(sender);
            assert(balance >= amount, 'balance too low');
            self.balances.write(sender, balance - amount);
            self.balances.write(recipient, self.balances.read(recipient) + amount);
            self.emit(Transfer { from: sender, to: recipient, value: amount });
            true
        }
    }
}
