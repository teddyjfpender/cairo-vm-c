//! Convert a trusted chain document to the word stream used by replay.
use cairo_vm_blood::batch;
use std::{
    env, fs,
    io::{self, Write},
};
fn main() -> Result<(), Box<dyn std::error::Error>> {
    let path = env::args_os().nth(1).ok_or("usage: encode DOCUMENT.json")?;
    let input = fs::read(path)?;
    let document = serde_json::from_slice(&input)?;
    let image = batch::encode(&document)?;
    io::stdout().lock().write_all(&image)?;
    Ok(())
}
