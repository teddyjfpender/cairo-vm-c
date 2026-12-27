//! The contract behind `make bench` and `make mix`. Written for this repository:
//! one entry point for each kind of work.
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

    // The parts of `make mix`. Each starts from a felt, so that every call can be new.

    /// What most contract code does: build and read arrays, add and compare u256
    /// balances, divide small numbers, multiply field elements.
    fn everyday(self: @T, start: felt252, rounds: u32) -> felt252;
    /// A chain of Pedersen hashes.
    fn pedersen(self: @T, start: felt252, rounds: u32) -> felt252;
    /// A chain of Poseidon permutations.
    fn poseidon(self: @T, start: felt252, rounds: u32) -> felt252;
    /// A chain of field divisions.
    fn quotients(self: @T, start: felt252, rounds: u32) -> felt252;
    /// An arithmetic circuit modulo a 254-bit prime, with one inverse.
    fn circuit(self: @T, start: felt252, rounds: u32) -> felt252;

    // Calls that no change may make slower. They are not part of the mix.

    /// A chain of Blake2s compressions.
    fn blake(self: @T, start: felt252, rounds: u32) -> felt252;
    /// The shortest call.
    fn nothing(self: @T, start: felt252) -> felt252;
    /// Write a slot, then fail.
    fn fail(ref self: T, start: felt252) -> felt252;
    /// Write a slot and call this contract again, `depth` times. The innermost call
    /// fails, and its caller goes on.
    fn nested(ref self: T, start: felt252, depth: u32) -> felt252;
}

#[starknet::contract]
mod Bench {
    use core::blake::{blake2s_compress, blake2s_finalize};
    use core::circuit::{
        AddInputResultTrait, CircuitElement, CircuitInput, CircuitInputs, CircuitModulus,
        CircuitOutputsTrait, EvalCircuitTrait, circuit_add, circuit_inverse, circuit_mul,
        circuit_sub, u384,
    };
    use core::dict::Felt252Dict;
    use core::ecdsa::check_ecdsa_signature;
    use core::pedersen::pedersen;
    use core::poseidon::hades_permutation;
    use starknet::storage::{
        Map, StorageMapReadAccess, StorageMapWriteAccess,
    };
    use starknet::syscalls::call_contract_syscall;
    use starknet::{ContractAddress, get_caller_address, get_contract_address};

    #[storage]
    struct Storage {
        balances: Map<ContractAddress, u256>,
        notes: Map<felt252, felt252>,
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

        fn everyday(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let start: u256 = start.into();
            let mut balances: Array<u256> = array![];
            let mut balance = u256 { low: start.low, high: 0 };
            let mut nonce: u64 = (start.high % 0x10000000000000000).try_into().unwrap();
            for i in 0..rounds {
                balance += u256 { low: 0xffffffffffff, high: i.into() };
                nonce = nonce / 3 + i.into();
                balances.append(balance);
            }
            let mut sum: felt252 = nonce.into();
            let mut above: u32 = 0;
            for x in balances.span() {
                if *x >= balance / 2 {
                    above += 1;
                }
                sum = sum * 31 + (*x.low).into() + (*x.high).into();
            }
            sum + above.into()
        }

        fn pedersen(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let mut x = start;
            for _ in 0..rounds {
                x = pedersen(x, start);
            }
            x
        }

        fn poseidon(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let mut x = start;
            for _ in 0..rounds {
                let (next, _, _) = hades_permutation(x, start, 2);
                x = next;
            }
            x
        }

        fn quotients(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let mut x = start;
            for _ in 0..rounds {
                x = core::felt252_div(start, (x + 1).try_into().unwrap()) + x;
            }
            x
        }

        fn circuit(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let a = CircuitElement::<CircuitInput<0>> {};
            let b = CircuitElement::<CircuitInput<1>> {};
            // Two gates of each kind, and the slope of a line through two points.
            let product = circuit_mul(a, b);
            let sum = circuit_add(product, a);
            let slope = circuit_mul(sum, circuit_inverse(circuit_sub(a, b)));
            let out = circuit_add(circuit_sub(circuit_mul(slope, slope), a), b);
            let modulus: CircuitModulus = [
                0x6871ca8d3c208c16d87cfd47, 0xb85045b68181585d97816a91, 0x30644e72e131a029, 0,
            ]
                .try_into()
                .unwrap();
            let mut x: u384 = start.into();
            for i in 0..rounds {
                let right: u384 = Into::<felt252, u384>::into(i.into());
                let done = (out,).new_inputs().next(x).next(right).done();
                x = done.eval(modulus).unwrap().get_output(out);
            }
            let x: u256 = x.try_into().unwrap();
            x.low.into()
        }

        fn blake(self: @ContractState, start: felt252, rounds: u32) -> felt252 {
            let start: u256 = start.into();
            let first: u32 = (start.low % 0x100000000).try_into().unwrap();
            let mut state = BoxTrait::new(
                [
                    0x6b08e647, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c,
                    0x1f83d9ab, 0x5be0cd19,
                ],
            );
            let message = BoxTrait::new([first, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15]);
            for i in 0..rounds {
                state = blake2s_compress(state, i * 64, message);
            }
            let [x, _, _, _, _, _, _, _] = blake2s_finalize(state, rounds * 64, message).unbox();
            x.into()
        }

        fn nothing(self: @ContractState, start: felt252) -> felt252 {
            start
        }

        fn fail(ref self: ContractState, start: felt252) -> felt252 {
            self.notes.write(start, start);
            core::panic_with_felt252(start)
        }

        fn nested(ref self: ContractState, start: felt252, depth: u32) -> felt252 {
            self.notes.write(start, start + 1);
            let here = get_contract_address();
            if depth == 0 {
                let failed = call_contract_syscall(here, selector!("fail"), [start].span());
                assert(failed.is_err(), 'the call should fail');
                return self.notes.read(start);
            }
            let words = [start, (depth - 1).into()].span();
            let out = call_contract_syscall(here, selector!("nested"), words).unwrap();
            *out[0] + self.notes.read(start)
        }
    }
}
