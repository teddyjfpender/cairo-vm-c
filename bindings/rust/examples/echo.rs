//! A Cairo 1 frame returning its calldata without changing state.
use cairo_vm_c::{Engine, Entry, Felt, Kind, Limits, Outcome, Profile, Request};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let engine = Engine::new(false)?;
    let words = [
        0x480a7ffa7fff8000, // gas
        0x480a7ffb7fff8000, // system
        0x480680017fff8000,
        0, // success
        0x480a7ffc7fff8000,
        0x480a7ffd7fff8000, // calldata span
        0x208b7fff7fff7ffe, // ret
    ]
    .map(Felt::from);
    let selector = Felt::from(1);
    let entry = Entry::new(Kind::External, selector, 0, &[])?;
    let class = engine.compile(&words, &[], &[entry])?;
    let limits = Limits {
        segments: 7,
        stack: 16,
        cells: 8,
        calldata: 2,
        steps: 6,
        flags: Limits::TRACE,
        ..Default::default()
    };
    let mut worker = class.worker(Kind::External, selector, Profile::Leaf, limits)?;
    let receipt = worker.execute(Request {
        gas: 11_000,
        steps: 6,
        args: &[Felt::from(42)],
        ..Default::default()
    })?;
    assert_eq!(receipt.outcome, Outcome::Return);
    assert_eq!(receipt.word(0)?, Felt::from(42));
    assert_eq!(receipt.witness()?.trace.len(), 6);
    println!("{} steps, {} gas left", receipt.steps, receipt.gas_left);
    Ok(())
}
