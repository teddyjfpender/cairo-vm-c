//! A contract compiled from Cairo, against what Starknet's own implementation
//! said about it: tests/starknet/expected.txt, which tests/starknet/README.md
//! explains. The same words, gas, steps, holes, builtins and error texts have to
//! come out of the safe interface.
use cairo_vm_c::*;
use std::{fs, str::SplitWhitespace};

/// The words of expected.txt, one after another.
struct Input<'a> {
    text: &'a str,
    words: SplitWhitespace<'a>,
}

impl<'a> Input<'a> {
    fn word(&mut self) -> &'a str {
        self.words.next().expect("more input")
    }

    fn expect(&mut self, label: &str) {
        assert_eq!(self.word(), label);
    }

    fn number(&mut self) -> u64 {
        self.word().parse().unwrap()
    }

    fn labelled(&mut self, label: &str) -> u64 {
        self.expect(label);
        self.number()
    }

    fn felt(&mut self) -> Felt {
        self.word().parse().unwrap()
    }

    fn felt_of(&mut self, label: &str) -> Felt {
        self.expect(label);
        self.felt()
    }

    fn felts(&mut self, label: &str) -> Vec<Felt> {
        let count = self.labelled(label);
        (0..count).map(|_| self.felt()).collect()
    }

    /// As many bytes as the number says, after the end of its line.
    fn text(&mut self, label: &str) -> &'a str {
        let count = self.labelled(label) as usize;
        let rest = self.words.clone().remainder_of(self.text);
        let (text, rest) = rest.strip_prefix('\n').unwrap().split_at(count);
        self.words = rest.split_whitespace();
        text
    }

    fn rules(&mut self) -> Rules {
        let mut prices = Vec::new();
        for syscall in Syscall::ALL {
            self.expect("syscall");
            self.expect(&syscall.to_string());
            let base = match self.number() {
                0 => Price::Absent, // it came later
                gas => Price::Gas(gas as u32),
            };
            prices.push((base, self.number()));
        }
        let base = |syscall| {
            let (base, item) = prices[syscall as usize];
            assert_eq!(item, 0);
            base
        };
        let with_items = |syscall| {
            let (base, item) = prices[syscall as usize];
            let item = match item {
                0 => Price::Free,
                gas => Price::Gas(gas as u32),
            };
            ItemPrice { base, item }
        };
        let syscalls = SyscallPrices {
            call_contract: base(Syscall::CallContract),
            deploy: with_items(Syscall::Deploy),
            emit_event: base(Syscall::EmitEvent),
            get_block_hash: base(Syscall::GetBlockHash),
            get_class_hash_at: base(Syscall::GetClassHashAt),
            get_execution_info: base(Syscall::GetExecutionInfo),
            keccak: with_items(Syscall::Keccak),
            library_call: base(Syscall::LibraryCall),
            meta_tx_v0: with_items(Syscall::MetaTxV0),
            replace_class: base(Syscall::ReplaceClass),
            secp256k1_add: base(Syscall::Secp256k1Add),
            secp256k1_get_point_from_x: base(Syscall::Secp256k1GetPointFromX),
            secp256k1_get_xy: base(Syscall::Secp256k1GetXy),
            secp256k1_mul: base(Syscall::Secp256k1Mul),
            secp256k1_new: base(Syscall::Secp256k1New),
            secp256r1_add: base(Syscall::Secp256r1Add),
            secp256r1_get_point_from_x: base(Syscall::Secp256r1GetPointFromX),
            secp256r1_get_xy: base(Syscall::Secp256r1GetXy),
            secp256r1_mul: base(Syscall::Secp256r1Mul),
            secp256r1_new: base(Syscall::Secp256r1New),
            send_message_to_l1: with_items(Syscall::SendMessageToL1),
            sha256_process_block: base(Syscall::Sha256ProcessBlock),
            sha512_process_block: base(Syscall::Sha512ProcessBlock),
            storage_read: base(Syscall::StorageRead),
            storage_write: base(Syscall::StorageWrite),
        };
        let builtin = |input: &mut Self, name| match input.labelled(name) {
            0 => Price::Free,
            gas => Price::Gas(gas as u32),
        };
        let permission = |input: &mut Self, name| match input.labelled(name) {
            1 => Permission::Allowed,
            2 => Permission::Forbidden,
            other => panic!("{name} {other}"),
        };
        Rules {
            syscalls,
            syscall_prepaid: self.labelled("prepaid") as u32,
            entry: self.labelled("entry") as u32,
            steps_call_gas: self.labelled("steps_call_gas"),
            builtins: BuiltinPrices {
                pedersen: builtin(self, "pedersen"),
                bitwise: builtin(self, "bitwise"),
                ec_op: builtin(self, "ec_op"),
                poseidon: builtin(self, "poseidon"),
                add_mod: builtin(self, "add_mod"),
                mul_mod: builtin(self, "mul_mod"),
                blake: builtin(self, "blake"),
            },
            max_depth: self.labelled("max_depth"),
            max_event_keys: self.labelled("max_event_keys"),
            max_event_data: self.labelled("max_event_data"),
            max_events: self.labelled("max_events"),
            block_hash_lag: self.labelled("block_hash_lag"),
            validate_block_unit: self.labelled("validate_block_unit"),
            validate_time_unit: self.labelled("validate_time_unit"),
            call_execute: permission(self, "call_execute"),
            validate_deploy: permission(self, "validate_deploy"),
            any_l1_address: Permission::Forbidden,
        }
    }

    fn block(&mut self) -> Block {
        Block {
            number: self.labelled("block"),
            timestamp: self.number(),
            sequencer: self.felt(),
        }
    }

    fn mode(&mut self) -> Mode {
        match self.labelled("mode") {
            1 => Mode::Execute,
            2 => Mode::Validate,
            other => panic!("mode {other}"),
        }
    }

    fn kind(&mut self) -> Kind {
        match self.labelled("kind") {
            1 => Kind::External,
            2 => Kind::Constructor,
            3 => Kind::L1Handler,
            other => panic!("kind {other}"),
        }
    }
}

/// What `SplitWhitespace` has not read yet, with the white space before it.
trait Remainder {
    fn remainder_of(self, text: &str) -> &str;
}

impl Remainder for SplitWhitespace<'_> {
    fn remainder_of(mut self, text: &str) -> &str {
        let Some(next) = self.next() else { return "" };
        // The next word lies in the text, so its address says where.
        let start = next.as_ptr() as usize - text.as_ptr() as usize;
        let space = text[..start].trim_end_matches(char::is_whitespace);
        &text[space.len()..]
    }
}

const PLAIN: u32 = 0xc1a55;
const BOUND: u32 = 0xb0;
const DATA_GAS: u32 = 0xda;

struct Node {
    class: Class,
    metering: Metering,
    meta_hash: Felt,
    simulation: bool,
}

fn class_at(contract: Felt) -> Felt {
    Felt::from(match contract.limbs()[0] {
        0x100 | 0x200 => PLAIN,
        0x300 => BOUND,
        0x400 => DATA_GAS,
        _ => 0,
    })
}

impl Node {
    fn code(&self, class_hash: Felt) -> Code {
        Code {
            class: self.class.clone(),
            metering: self.metering,
            shown: Shown {
                version_1: class_hash == Felt::from(BOUND),
                two_bounds: class_hash == Felt::from(DATA_GAS),
            },
        }
    }
}

impl Host for Node {
    fn class_hash(&mut self, contract: Felt) -> Result<Felt, Stop> {
        Ok(class_at(contract))
    }

    fn class_code(&mut self, class_hash: Felt) -> Result<Option<Code>, Stop> {
        let declared = class_hash != Felt::from(0xdead_u32);
        Ok(declared.then(|| self.code(class_hash)))
    }

    fn block_hash(&mut self, number: u64) -> Result<Felt, Stop> {
        Ok(Felt::from(number + 5000))
    }

    fn deploy_address(&mut self, deploy: &Deploy<'_>) -> Result<Felt, Stop> {
        Ok(deploy.address())
    }

    /// Computing it is the host's work: this is the one that Starknet computed.
    fn meta_tx(&mut self, meta: &MetaTx<'_>) -> Result<Felt, Stop> {
        assert_eq!(meta.simulation, self.simulation);
        Ok(self.meta_hash)
    }
}

fn one_case(
    input: &mut Input<'_>,
    worker: &mut Worker,
    node: &mut Node,
    rules: &Rules,
    block: &Block,
) {
    input.expect("case");
    let name = input.word();
    let (mode, kind) = (input.mode(), input.kind());
    let contract = input.felt_of("contract");
    let caller = input.felt_of("caller");
    let selector = input.felt_of("selector");
    let args = input.felts("data");
    let [version, _, simulation, _] = input.felt_of("version").limbs();
    let account = input.felt_of("account");
    let max_fee = input.felt_of("max_fee").to_u128().unwrap();
    let signature = input.felts("signature");
    let hash = input.felt_of("hash");
    let chain_id = input.felt_of("chain");
    let nonce = input.felt_of("nonce");
    let (paymaster, deployment, proof_facts);
    let version = if input.word() == "old" {
        Version::Old {
            version: version as u8,
            max_fee,
        }
    } else {
        let bounds = input.felts("bounds");
        let names = ["L1_GAS", "L2_GAS", "L1_DATA"].map(Felt::short_string);
        let bound = |i| {
            let of = bounds.chunks(3).nth(i)?;
            assert_eq!(of[0], names[i]);
            Some(Bound {
                max_amount: of[1].limbs()[0],
                max_price: of[2].to_u128().unwrap(),
            })
        };
        let tip = input.felt_of("tip").limbs()[0];
        paymaster = input.felts("paymaster");
        let nonce_da_mode = input.felt_of("nonce_da_mode");
        let fee_da_mode = input.felt_of("fee_da_mode");
        deployment = input.felts("deployment");
        proof_facts = input.felts("proof_facts");
        Version::V3 {
            l1_gas: bound(0).unwrap(),
            l2_gas: bound(1).unwrap(),
            l1_data_gas: bound(2),
            tip,
            paymaster: &paymaster,
            nonce_da_mode,
            fee_da_mode,
            deployment: &deployment,
            proof_facts: &proof_facts,
        }
    };
    let tx = Transaction {
        hash,
        chain_id,
        account,
        nonce,
        signature: &signature,
        simulation: simulation == 1,
        version,
    };
    let gas = input.labelled("gas");
    let gas_used = input.number();
    let by_gas = (input.labelled("failed"), input.felts("result"));
    let (steps, holes) = (input.labelled("steps"), input.number());
    let builtins: Vec<_> = (0..input.labelled("builtins"))
        .map(|_| (Builtin::from_name(input.word()).unwrap(), input.number()))
        .collect();
    let by_steps = (input.labelled("by_steps"), input.felts("result"));
    if by_gas.1.len() > 11 {
        node.meta_hash = by_gas.1[11];
    }
    node.simulation = tx.simulation;
    let mut seed = [0; 32];
    seed[0] = 1; // the point does not show in the result

    let class_hash = class_at(contract);
    for (metering, (failed, result)) in [(Metering::Gas, by_gas), (Metering::Steps, by_steps)] {
        node.metering = metering;
        let code = node.code(class_hash);
        let call = Call {
            rules,
            code: &code,
            class_hash,
            mode,
            kind,
            contract,
            selector,
            caller,
            args: &args,
            gas,
            steps: Some(1_000_000),
            block: Some(block),
            tx: Some(&tx),
            seed: Some(seed),
            count_holes: true,
        };
        let receipt = worker.call(node, &call).unwrap();
        let output = match (&receipt.outcome, failed) {
            (Outcome::Returned(output), 0) | (Outcome::Panicked(output), 1) => output,
            other => panic!("{name}: {other:?}"),
        };
        assert_eq!(output.result, result, "{name}");
        if metering == Metering::Gas {
            assert_eq!(receipt.gas_used, gas_used, "{name}");
        }
        assert_eq!(output.total.steps, steps, "{name}");
        assert_eq!(output.total.holes, Some(holes), "{name}");
        for builtin in Builtin::ALL {
            let expected = builtins.iter().find(|(b, _)| *b == builtin);
            let expected = expected.map_or(0, |(_, count)| *count);
            assert_eq!(output.total.builtin(builtin), expected, "{name} {builtin}");
        }
    }
}

fn one_text(
    input: &mut Input<'_>,
    worker: &mut Worker,
    node: &mut Node,
    rules: &Rules,
    block: &Block,
    strip: bool,
) -> usize {
    input.expect("text");
    let name = input.word();
    let (mode, kind) = (input.mode(), input.kind());
    let contract = input.felt_of("contract");
    let caller = input.felt_of("caller");
    let selector = input.felt_of("selector");
    let args = input.felts("data");
    let steps = input.labelled("steps");
    let tx = Transaction {
        hash: Felt::ZERO,
        chain_id: Felt::ONE,
        account: Felt::ZERO,
        nonce: Felt::ZERO,
        signature: &[],
        simulation: false,
        version: Version::Old {
            version: 1,
            max_fee: 0,
        },
    };
    let mut compared = 0;
    for (label, metering) in [("by_steps", Metering::Steps), ("by_gas", Metering::Gas)] {
        let text = input.text(label);
        node.metering = metering;
        let code = node.code(Felt::from(PLAIN));
        let call = Call {
            rules,
            code: &code,
            class_hash: class_at(contract),
            mode,
            kind,
            contract,
            selector,
            caller,
            args: &args,
            gas: 1_000_000_000,
            steps: Some(steps),
            block: Some(block),
            tx: Some(&tx),
            seed: None,
            count_holes: false,
        };
        let receipt = worker.call(node, &call).unwrap();
        let got = worker.revert_text(strip);
        assert_eq!(got.as_deref().unwrap_or(""), text, "{name} {label}");
        assert_eq!(receipt.returned().is_ok(), text.is_empty(), "{name}");
        compared += usize::from(!text.is_empty());
    }
    compared
}

#[test]
fn the_same_as_on_starknet() {
    let read = |name| fs::read_to_string(format!("../../tests/starknet/{name}")).unwrap();
    let file = read("expected.txt");
    let (_comment, text) = file.split_once('\n').unwrap();
    let mut input = Input {
        text,
        words: text.split_whitespace(),
    };
    let engine = Engine::new().unwrap();
    let mut worker = Worker::new(&engine).unwrap();
    let mut node = Node {
        class: Class::from_casm(&engine, read("given.casm.json")).unwrap(),
        metering: Metering::Gas,
        meta_hash: Felt::ZERO,
        simulation: false,
    };
    let (mut calls, mut last) = (0, None);
    for name in ["starknet_0_14_4", "primes", "starknet_0_13_3_by_gas"] {
        input.expect("rules");
        input.expect(name);
        let rules = input.rules();
        // The table of this crate is the one of Starknet.
        assert_eq!(rules == STARKNET_0_14_4, name == "starknet_0_14_4");
        let block = input.block();
        for _ in 0..input.labelled("cases") {
            one_case(&mut input, &mut worker, &mut node, &rules, &block);
            calls += 1;
        }
        last = Some(block);
    }
    let (failures, block) = (input.labelled("texts"), last.unwrap());
    let mut texts = 0;
    for _ in 0..2 {
        input.expect("rules");
        input.word();
        let rules = input.rules();
        let strip = input.labelled("strip") == 1;
        for _ in 0..failures {
            texts += one_text(&mut input, &mut worker, &mut node, &rules, &block, strip);
        }
    }
    // The published tables of every version fit into `Rules`.
    let versions = input.labelled("versions");
    for _ in 0..versions {
        input.expect("rules");
        input.word();
        input.rules();
    }
    assert_eq!(input.words.next(), None);
    assert_eq!((calls, texts, versions), (224, 108, 15));
}
