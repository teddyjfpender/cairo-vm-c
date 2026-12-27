//! A contract that tells what it is shown, and one entry point for each builtin
//! whose price compiled code looks up.
mod account;
mod hello;
mod play;

#[starknet::contract(account)]
mod Given {
    use core::blake::{blake2s_compress, blake2s_finalize};
    use core::circuit::{
        AddInputResultTrait, CircuitElement, CircuitInput, CircuitInputs, CircuitModulus,
        CircuitOutputsTrait, EvalCircuitTrait, circuit_add, circuit_mul, u384,
    };
    use core::ec::{EcPointTrait, EcStateTrait, stark_curve};
    use core::pedersen::pedersen as pedersen_hash;
    use core::poseidon::hades_permutation;
    use starknet::syscalls::{
        call_contract_syscall, deploy_syscall, emit_event_syscall, get_block_hash_syscall,
        get_execution_info_v3_syscall, library_call_syscall, meta_tx_v0_syscall,
        send_message_to_l1_syscall,
    };
    use starknet::{ClassHash, ContractAddress, SyscallResultTrait};

    #[storage]
    struct Storage {}

    /// Fails, or calls that contract, or does nothing if it is 1.
    #[constructor]
    fn constructor(ref self: ContractState, to: felt252) {
        assert(to != 0, 'NO CONTRACT');
        if to != 1 {
            call_contract_syscall(to.try_into().unwrap(), selector!("info"), array![].span())
                .unwrap_syscall();
        }
    }

    /// Every cell of the three structs, in order. A span is its length and its
    /// elements.
    fn shown() -> Array<felt252> {
        let info = get_execution_info_v3_syscall().unwrap_syscall().unbox();
        let mut out = array![];
        info.block_info.unbox().serialize(ref out);
        info.tx_info.unbox().serialize(ref out);
        info.caller_address.serialize(ref out);
        info.contract_address.serialize(ref out);
        info.entry_point_selector.serialize(ref out);
        out
    }

    #[external(v0)]
    fn __validate__(self: @ContractState, data: Array<felt252>) -> Array<felt252> {
        shown()
    }

    /// Without data: what this contract is shown. With a contract and a selector,
    /// what that one returns. With a class, a selector and a third word, what the
    /// class returns.
    #[external(v0)]
    fn __execute__(ref self: ContractState, data: Array<felt252>) -> Array<felt252> {
        let none = array![].span();
        let mut back = if data.len() == 2 {
            call_contract_syscall((*data[0]).try_into().unwrap(), *data[1], none)
        } else if data.len() == 3 {
            library_call_syscall((*data[0]).try_into().unwrap(), *data[1], none)
        } else {
            return shown();
        }
            .unwrap_syscall();
        Serde::deserialize(ref back).unwrap()
    }

    /// An L1 handler returns nothing, so this one panics with what it saw.
    #[l1_handler]
    fn handle(ref self: ContractState, from_address: felt252) {
        core::panics::panic(shown())
    }

    #[external(v0)]
    fn info(self: @ContractState) -> Array<felt252> {
        shown()
    }

    #[external(v0)]
    fn call(
        self: @ContractState, to: ContractAddress, selector: felt252, arguments: Span<felt252>,
    ) -> Span<felt252> {
        call_contract_syscall(to, selector, arguments).unwrap_syscall()
    }

    #[external(v0)]
    fn library(self: @ContractState, class: ClassHash, selector: felt252) -> Span<felt252> {
        library_call_syscall(class, selector, array![].span()).unwrap_syscall()
    }

    /// Runs __execute__ of a contract as a version 0 transaction with this data
    /// and signature.
    #[external(v0)]
    fn meta(
        ref self: ContractState, to: ContractAddress, data: Span<felt252>, signature: Span<felt252>,
    ) -> Span<felt252> {
        let mut arguments = array![];
        data.serialize(ref arguments);
        meta_tx_v0_syscall(to, selector!("__execute__"), arguments.span(), signature)
            .unwrap_syscall()
    }

    /// Deploys this class n times at one address.
    #[external(v0)]
    fn deploy(ref self: ContractState, class: ClassHash, to: felt252, n: u32) {
        for _ in 0..n {
            deploy_syscall(class, 0, array![to].span(), false).unwrap_syscall();
        }
    }

    #[external(v0)]
    fn send(ref self: ContractState, to: felt252) {
        send_message_to_l1_syscall(to, array![].span()).unwrap_syscall();
    }

    #[external(v0)]
    fn emit(ref self: ContractState, keys: Array<felt252>, data: Array<felt252>) {
        emit_event_syscall(keys.span(), data.span()).unwrap_syscall();
    }

    #[external(v0)]
    fn say(self: @ContractState, short: bool) {
        assert(!short, 'NO');
        panic!("a text that is longer than one felt can hold: {}", 7);
    }

    /// Calls a contract from the last of n functions, each called by the one before.
    #[external(v0)]
    fn dive(self: @ContractState, n: u32, to: ContractAddress) -> u32 {
        sink(n, to)
    }

    #[inline(never)]
    fn sink(n: u32, to: ContractAddress) -> u32 {
        if n > 0 {
            return sink(n - 1, to) + 1;
        }
        call_contract_syscall(to, selector!("info"), array![].span()).unwrap_syscall().len()
    }

    #[external(v0)]
    fn block_hash(self: @ContractState, number: u64) -> felt252 {
        get_block_hash_syscall(number).unwrap_syscall()
    }

    #[external(v0)]
    fn pedersen(self: @ContractState, n: u32) -> felt252 {
        let mut x = 1;
        for i in 0..n {
            x = pedersen_hash(x, i.into());
        }
        x
    }

    #[external(v0)]
    fn bitwise(self: @ContractState, n: u32) -> u128 {
        let mut x = 0x123456789abcdef;
        for i in 0..n {
            x = (x ^ i.into()) | 0x100;
        }
        x
    }

    #[external(v0)]
    fn ec_op(self: @ContractState, n: u32) -> felt252 {
        let point = EcPointTrait::new_from_x(stark_curve::GEN_X).unwrap().try_into().unwrap();
        let mut state = EcStateTrait::init();
        for i in 0..n {
            state.add_mul(i.into() + 1, point);
        }
        state.finalize_nz().unwrap().x()
    }

    #[external(v0)]
    fn poseidon(self: @ContractState, n: u32) -> felt252 {
        let mut x = 1;
        for i in 0..n {
            let (y, _, _) = hades_permutation(x, i.into(), 2);
            x = y;
        }
        x
    }

    /// (a + b) mod p, in a circuit that has no multiplication.
    #[external(v0)]
    fn add_mod(self: @ContractState, n: u32) -> u256 {
        let a = CircuitElement::<CircuitInput<0>> {};
        let b = CircuitElement::<CircuitInput<1>> {};
        let sum = circuit_add(a, b);
        let p: CircuitModulus = [97, 0, 0, 0].try_into().unwrap();
        let mut x = u384 { limb0: 50, limb1: 0, limb2: 0, limb3: 0 };
        for _ in 0..n {
            x = (sum,)
                .new_inputs()
                .next(x)
                .next([60, 0, 0, 0])
                .done()
                .eval(p)
                .unwrap()
                .get_output(sum);
        }
        x.try_into().unwrap()
    }

    /// (a * b) mod p.
    #[external(v0)]
    fn mul_mod(self: @ContractState, n: u32) -> u256 {
        let a = CircuitElement::<CircuitInput<0>> {};
        let b = CircuitElement::<CircuitInput<1>> {};
        let product = circuit_mul(a, b);
        let p: CircuitModulus = [97, 0, 0, 0].try_into().unwrap();
        let mut x = u384 { limb0: 50, limb1: 0, limb2: 0, limb3: 0 };
        for _ in 0..n {
            x = (product,)
                .new_inputs()
                .next(x)
                .next([60, 0, 0, 0])
                .done()
                .eval(p)
                .unwrap()
                .get_output(product);
        }
        x.try_into().unwrap()
    }

    #[external(v0)]
    fn blake(self: @ContractState, n: u32) -> u32 {
        let mut state = BoxTrait::new(
            [
                0x6b08e647, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
                0x5be0cd19,
            ],
        );
        let block = BoxTrait::new([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16]);
        for i in 0..n {
            state = blake2s_compress(state, (i + 1) * 64, block);
        }
        let [first, _, _, _, _, _, _, _] = blake2s_finalize(state, (n + 1) * 64, block).unbox();
        first
    }
}
