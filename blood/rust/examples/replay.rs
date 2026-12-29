//! Run one authenticated batch, optionally comparing both modes and the CLI.
use cairo_vm_blood::{replay_into, Error, Executor, Mode};
use std::{
    env, fs,
    io::{self, Write},
};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = env::args_os().skip(1);
    let image = fs::read(args.next().ok_or("usage: replay IMAGE [EXPECTED_JSONL]")?)?;
    let mut engine = Executor::default();
    if let Some(expected) = args.next() {
        let expected = fs::read(expected)?;
        let mut short = [0xa5; 8];
        assert!(
            matches!(replay_into(&image, Mode::Fast, &mut short), Err(Error::Capacity(n)) if n == expected.len())
        );
        assert_eq!(short, [0xa5; 8]);
        assert_eq!(engine.execute_jsonl(&image)?, expected);
        let blocks = engine.execute(&image)?;
        assert_eq!(blocks, Executor::new(Mode::Reference).execute(&image)?);
        for workers in [2, 4, 8] {
            let mut parallel = Executor::with_workers(workers)?;
            assert_eq!(parallel.execute_jsonl(&image)?, expected);
            let mut invalid = image.clone();
            invalid.extend_from_slice(b"\n0x0\n");
            assert!(matches!(
                parallel.execute(&invalid),
                Err(Error::Rejected(_))
            ));
            assert_eq!(parallel.execute_jsonl(&image)?, expected);
        }
        // Exercise two independent host threads with active Blood task
        // scopes. Each thread registers and retires its own runtime state.
        std::thread::scope(|scope| {
            let check = || {
                let mut host = Executor::with_workers(2)?;
                assert_eq!(host.execute_jsonl(&image)?, expected);
                Ok::<(), Error>(())
            };
            let other = scope.spawn(check);
            check()?;
            other.join().expect("concurrent replay panicked")
        })?;
        eprintln!(
            "Verified {} blocks and {} receipts",
            blocks.len(),
            blocks.iter().map(Vec::len).sum::<usize>()
        );
    } else {
        io::stdout()
            .lock()
            .write_all(engine.execute_jsonl(&image)?)?;
    }
    Ok(())
}
