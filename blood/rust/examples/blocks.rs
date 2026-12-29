//! Execute an authenticated portable batch, emitting the ordered effects
//! as [height, [[kind, contract, key, value], ...]] for host verification.
use cairo_vm_blood::Executor;
use std::{
    env, fs,
    io::{self, Write},
};
fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = env::args().skip(1);
    let input = fs::read(args.next().ok_or("usage: blocks DOCUMENT.json [WORKERS]")?)?;
    let mut executor = Executor::with_workers(args.next().as_deref().unwrap_or("1").parse()?)?;
    let output = executor.execute_document(&input)?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    for block in output {
        let mut changes = Vec::new();
        for (a, n) in block.diff.nonces {
            changes.push(("N", a, "0x0".to_owned(), format!("{n:#x}")));
        }
        for (a, h) in block.diff.classes {
            changes.push(("H", a, "0x0".to_owned(), h));
        }
        for ((a, k), v) in block.diff.storage {
            changes.push(("S", a, k, v));
        }
        serde_json::to_writer(&mut out, &(block.height, changes))?;
        writeln!(out)?;
    }
    out.flush()?;
    Ok(())
}
