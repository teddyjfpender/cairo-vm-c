//! The contract of examples/transaction.c: an account, and the token that it
//! pays its fee with. One class for both, to keep the example short.
#[starknet::contract(account)]
mod Account {
    use starknet::account::Call;
    use starknet::storage::{Map, StorageMapReadAccess, StorageMapWriteAccess};
    use starknet::syscalls::call_contract_syscall;
    use starknet::{ContractAddress, SyscallResultTrait, get_caller_address, get_tx_info};

    #[storage]
    struct Storage {
        ERC20_balances: Map<ContractAddress, u256>,
    }

    /// A real account checks a signature here. This one wants a password.
    #[external(v0)]
    fn __validate__(self: @ContractState, calls: Array<Call>) -> felt252 {
        assert(get_tx_info().unbox().signature == ['PASSWORD'].span(), 'WRONG SIGNATURE');
        starknet::VALIDATED
    }

    #[external(v0)]
    fn __execute__(ref self: ContractState, calls: Array<Call>) -> Array<Span<felt252>> {
        let mut out = array![];
        for Call { to, selector, calldata } in calls {
            out.append(call_contract_syscall(to, selector, calldata).unwrap_syscall());
        }
        out
    }

    #[external(v0)]
    fn transfer(ref self: ContractState, recipient: ContractAddress, amount: u256) -> bool {
        let sender = get_caller_address();
        let balance = self.ERC20_balances.read(sender);
        assert(balance >= amount, 'NO MONEY');
        self.ERC20_balances.write(sender, balance - amount);
        self.ERC20_balances.write(recipient, self.ERC20_balances.read(recipient) + amount);
        true
    }
}
