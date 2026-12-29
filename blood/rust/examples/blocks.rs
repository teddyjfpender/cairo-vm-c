//! Execute an authenticated portable batch, emitting the ordered effects
//! as [height, [[kind, contract, key, value], ...]] for host verification.
use cairo_vm_blood::{batch::Registry, Executor};
use serde_json::Value;
use std::{
    env, fs,
    io::{self, Write},
};
fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = env::args().skip(1);
    let input = fs::read(args.next().ok_or("usage: blocks DOCUMENT.json [WORKERS]")?)?;
    let doc: Value = serde_json::from_slice(&input)?;
    if doc["chain_id"] != "SN_MAIN" {
        return Err("expected SN_MAIN".into());
    }
    let mut executor = Executor::with_workers(args.next().as_deref().unwrap_or("1").parse()?)?;
    let registry = Registry::prepare(&doc["classes"])?;
    let blocks = doc["blocks"].as_array().ok_or("expected blocks")?;
    let output = executor.execute_blocks(&registry, &doc["parent"], blocks)?;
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
