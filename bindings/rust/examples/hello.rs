//! The smallest call: a contract that adds two numbers and asks nobody.
use cairo_vm_c::*;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let engine = Engine::new()?; // one per program
    let casm = include_str!("../../../examples/hello.casm.json"); // from Scarb
    let class = Class::from_casm(&engine, casm)?; // once per class
    let mut worker = Worker::new(&engine)?; // one per thread

    let code = Code {
        class,
        metering: Metering::Gas, // Sierra 1.7 or later
        shown: Shown::AS_IT_IS,
    };
    let call = Call {
        rules: &STARKNET_0_14_4,
        code: &code,
        class_hash: Felt::ZERO,
        mode: Mode::Execute,
        kind: Kind::External,
        contract: Felt::from(0x100),
        selector: Felt::selector("add"),
        caller: Felt::ZERO,
        args: &[Felt::from(40), Felt::from(2)],
        gas: 100_000,
        steps: None,
        block: None, // the contract asks for none of these
        tx: None,
        seed: None,
        count_holes: false,
    };
    let receipt = worker.call(&mut (), &call)?;
    println!("{receipt}");
    assert_eq!(receipt.returned()?.result, [Felt::from(42)]);
    Ok(())
}
