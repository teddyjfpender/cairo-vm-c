//! A token transfer on a state in memory, with its receipt. Then one that fails.
//! The contract is tests/starknet/src/account.cairo, compiled by Scarb.
use cairo_vm_c::*;
use std::{collections::HashMap, error::Error};

/// All of the state that this program has.
struct Memory {
    slots: HashMap<(Felt, Felt), Felt>,
}

/// The token reads and writes slots and calls nobody. A contract that asked for
/// more would get no verdict, and the error would name the missing method.
impl Host for Memory {
    fn storage(&mut self, contract: Felt, key: Felt) -> Result<Felt, Stop> {
        let slot = self.slots.get(&(contract, key));
        Ok(slot.copied().unwrap_or(Felt::ZERO)) // never written: zero
    }
}

impl Memory {
    /// Make the changes of a call that returned. The library never does.
    fn apply(&mut self, output: &Output) {
        for change in output.changes() {
            match *change {
                AccessKind::Write {
                    contract,
                    key,
                    value,
                } => self.slots.insert((contract, key), value),
                _ => unreachable!("the token deploys and replaces nothing"),
            };
        }
    }
}

/// Where the token keeps the low half of a balance.
fn balance_of(account: Felt) -> Felt {
    Felt::pedersen(Felt::selector("ERC20_balances"), account)
}

fn main() -> Result<(), Box<dyn Error>> {
    let [token, alice, bob] = [0x70, 0xa11ce, 0xb0b].map(Felt::from);
    let engine = Engine::new()?;
    let casm = include_str!("../../../examples/account.casm.json");
    let code = Code {
        class: Class::from_casm(&engine, casm)?,
        metering: Metering::Gas, // Sierra 1.7 or later
        shown: Shown::AS_IT_IS,
    };
    let mut worker = Worker::new(&engine)?;
    let mut state = Memory {
        slots: HashMap::from([((token, balance_of(alice)), Felt::from(1000))]),
    };

    // The token asks who calls it. The answer comes with block and transaction.
    let block = Block {
        number: 1000,
        timestamp: 1_700_000_000,
        sequencer: Felt::from(0x5e9),
    };
    let nothing = Bound {
        max_amount: 0,
        max_price: 0,
    };
    let tx = Transaction {
        hash: Felt::from(0x7a54),
        chain_id: Felt::short_string("SN_SEPOLIA"),
        account: alice,
        nonce: Felt::ZERO,
        signature: &[],
        simulation: false,
        version: Version::V3 {
            l1_gas: nothing,
            l2_gas: Bound {
                max_amount: 1_000_000,
                max_price: 1,
            },
            l1_data_gas: Some(nothing),
            tip: 0,
            paymaster: &[],
            nonce_da_mode: Felt::ZERO,
            fee_da_mode: Felt::ZERO,
            deployment: &[],
            proof_facts: &[],
        },
    };

    for amount in [300, 5000] {
        let call = Call {
            rules: &STARKNET_0_14_4,
            code: &code,
            class_hash: Felt::from(0xc1a55),
            mode: Mode::Execute,
            kind: Kind::External,
            contract: token,
            selector: Felt::selector("transfer"),
            caller: alice,
            args: &[bob, amount.into(), Felt::ZERO], // a u256 is two felts
            gas: 1_000_000,
            steps: None, // for classes metered by steps
            block: Some(&block),
            tx: Some(&tx),
            seed: None, // for contracts that need a random curve point
            count_holes: false,
        };
        let receipt = worker.call(&mut state, &call)?;
        println!("Alice sends Bob {amount}: {receipt}\n");
        if let Ok(output) = receipt.returned() {
            state.apply(output);
        }
    }

    let balance = |who| state.slots[&(token, balance_of(who))];
    assert_eq!(balance(alice), Felt::from(700));
    assert_eq!(balance(bob), Felt::from(300));
    println!("Alice has 700, Bob has 300");
    Ok(())
}
