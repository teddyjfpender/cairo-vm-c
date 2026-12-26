//! Run a contract that returns its arguments, through the C interface.
use cairo_vm_c::raw::*;
use std::{ffi::CStr, ptr, slice};

/// Prices of a made-up protocol version: an entry costs 10,000 and there are
/// no syscalls. See examples/starknet_0_14_4.h for the real tables.
fn rules() -> CvmRules {
    const NONE: [CvmPrice; 1] = [CvmPrice { base: 0, item: 0 }];
    CvmRules {
        syscalls: NONE.as_ptr(),
        entry: 10_000,
        max_depth: 50,
        ..Default::default()
    }
}

fn main() {
    let word = |n| Felt { limb: [n, 0, 0, 0] };
    let code = [
        0x480a7ffa7fff8000, // gas
        0x480a7ffb7fff8000, // syscall pointer
        0x480680017fff8000,
        0, // success
        0x480a7ffc7fff8000,
        0x480a7ffd7fff8000, // the arguments
        0x208b7fff7fff7ffe, // return
    ]
    .map(word);
    let entry = CvmEntry {
        selector: word(1),
        kind: CVM_EXTERNAL,
        ..Default::default()
    };
    let args = [word(42)];
    let rules = rules();
    let mut engine = ptr::null_mut();
    let mut class = ptr::null_mut();
    let mut worker = ptr::null_mut();
    let mut receipt = CvmReceipt::default();
    // SAFETY: every pointer is valid during the call that gets it, and what the
    // receipt lends is read before the worker is destroyed.
    unsafe {
        assert_eq!(cvm_engine_create(CVM_ABI_VERSION, 0, &mut engine), CVM_OK);
        let made = cvm_class_compile(
            engine,
            code.as_ptr(),
            code.len(),
            ptr::null(),
            0,
            &entry,
            1,
            &mut class,
            ptr::null_mut(),
        );
        assert_eq!(made, CVM_OK);
        assert_eq!(cvm_worker_create(engine, ptr::null(), &mut worker), CVM_OK);
        let request = CvmRequest {
            rules: &rules,
            code: CvmCode {
                image: class,
                ..Default::default()
            },
            kind: CVM_EXTERNAL,
            selector: entry.selector,
            args: args.as_ptr(),
            count: args.len(),
            gas: 11_000,
            ..Default::default()
        };
        let status = cvm_worker_call(worker, &request, &mut receipt);
        println!(
            "{}",
            CStr::from_ptr(cvm_status_text(status)).to_str().unwrap()
        );
        assert_eq!(status, CVM_RETURNED);
        let result = slice::from_raw_parts(receipt.result, receipt.result_count);
        println!(
            "echo {}, {} steps, {} gas used",
            result[0].limb[0], receipt.total.steps, receipt.gas_used
        );
        cvm_worker_destroy(worker);
        cvm_class_destroy(class);
        cvm_engine_destroy(engine);
    }
}
