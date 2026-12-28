//! Standalone count of heap requests while translating account envelopes.
//! The driver stops at the executor boundary without executing a transaction.
#![allow(dead_code)]
use blockifier_c as bf;
use starknet_api::executable_transaction::AccountTransaction;
use std::alloc::{GlobalAlloc, Layout, System};
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

#[path = "translation/after.rs"]
mod after;
#[path = "translation/before.rs"]
mod before;

static REQUESTS: AtomicUsize = AtomicUsize::new(0);

#[global_allocator]
static COUNTER: Counter = Counter;
struct Counter;

// SAFETY: Nothing changes the allocation layout, lifetime or address. The
// counter uses no heap. Forward every request unchanged to the same System.
unsafe impl GlobalAlloc for Counter {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        REQUESTS.fetch_add(1, Relaxed);
        unsafe { System.alloc(layout) }
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        REQUESTS.fetch_add(1, Relaxed);
        unsafe { System.alloc_zeroed(layout) }
    }
    unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, size: usize) -> *mut u8 {
        REQUESTS.fetch_add(1, Relaxed);
        unsafe { System.realloc(ptr, layout, size) }
    }
    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        unsafe { System.dealloc(ptr, layout) }
    }
}

mod fixture {
    include!("../main.rs");
    use starknet_api::transaction::fields::TransactionSignature;

    pub fn payload(n: usize) -> Vec<Account> {
        (0..n)
            .map(|i| {
                let InvokeTransaction::V3(mut v) = transaction(i) else {
                    unreachable!()
                };
                let mut words = vec![Felt::ONE];
                words.extend(v.calldata.0.iter().copied());
                v.calldata = words.into();
                // Signature-shaped words. No signatures are checked or charged here.
                v.signature = TransactionSignature(vec![Felt::from(i as u64), -Felt::ONE].into());
                Account::Invoke(
                    Invoke::create(InvokeTransaction::V3(v), &ChainId::Mainnet).unwrap(),
                )
            })
            .collect()
    }
}

fn measure(txs: &[AccountTransaction], optimized: bool) -> usize {
    let stop = bf::Error {
        index: txs.len(),
        reason: bf::Failure::Local,
    };
    let mut observed = None;
    let visit = |inputs: &[bf::Transaction<'_>]| -> Result<(bf::Candidate, ()), bf::Error> {
        observed = Some(REQUESTS.load(Relaxed));
        assert_eq!(inputs.len(), txs.len());
        for (input, tx) in inputs.iter().zip(txs) {
            let AccountTransaction::Invoke(t) = tx else {
                unreachable!()
            };
            let starknet_api::transaction::InvokeTransaction::V3(v) = &t.tx else {
                unreachable!()
            };
            assert_eq!(input.sender, after::felt(v.sender_address.into()));
            assert_eq!(input.nonce, after::felt(v.nonce.0));
            assert!(input.calldata.iter().copied().eq(v
                .calldata
                .0
                .iter()
                .copied()
                .map(after::felt)));
            assert!(input.signature.iter().copied().eq(v
                .signature
                .0
                .iter()
                .copied()
                .map(after::felt)));
        }
        Err(stop)
    };
    REQUESTS.store(0, Relaxed);
    if optimized {
        assert_eq!(
            after::verified(txs, visit).unwrap_err(),
            after::Error::Execution(stop)
        );
    } else {
        assert_eq!(
            before::verified(txs, visit).unwrap_err(),
            before::Error::Execution(stop)
        );
    }
    observed.expect("missing conversion")
}

fn main() {
    for n in [0, 4, 32, 128] {
        let payload = fixture::payload(n);
        let old = measure(&payload, false);
        let new = measure(&payload, true);
        assert_eq!(new, measure(&payload, true));
        assert_eq!(old, measure(&payload, false));
        assert!(if n == 0 {
            new == 0
        } else {
            new <= 3 && new < old
        });
        println!("invokes={n} before={old} after={new}");
    }
}
