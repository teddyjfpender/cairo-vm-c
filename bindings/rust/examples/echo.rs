//! Run a contract that returns its arguments, through the C interface.
use cairo_vm_c::raw::*;
use std::{ffi::CStr, ptr, slice};

/// The rules of Starknet 0.14.4, but without its syscalls: a contract that makes
/// one ends with `CVM_UNSUPPORTED`. examples/starknet_0_14_4.h has their prices.
fn rules(syscalls: &[CvmPrice]) -> CvmRules {
    CvmRules {
        syscalls: syscalls.as_ptr(),
        syscall_count: syscalls.len(),
        syscall_prepaid: 10_000,
        entry: 10_000,
        steps_call_gas: 10_000_000_000,
        builtins: CvmBuiltinPrices {
            pedersen: 4050,
            bitwise: 583,
            ec_op: 4085,
            poseidon: 491,
            add_mod: 230,
            mul_mod: 604,
            blake: 3334,
        },
        max_depth: 50,
        max_event_keys: 50,
        max_event_data: 300,
        max_events: 3000,
        block_hash_lag: 10,
        validate_block_unit: 100,
        validate_time_unit: 3600,
        call_execute: CVM_FORBIDDEN,
        validate_deploy: CVM_FORBIDDEN,
        any_l1_address: CVM_FORBIDDEN,
    }
}

/// The four syscalls with a price per item need one here too.
fn no_syscalls() -> [CvmPrice; CVM_SYS_COUNT] {
    let mut prices = [CvmPrice {
        base: CVM_NO_PRICE,
        item: 0,
    }; CVM_SYS_COUNT];
    for sys in [
        CVM_SYS_DEPLOY,
        CVM_SYS_KECCAK,
        CVM_SYS_META_TX_V0,
        CVM_SYS_SEND_MESSAGE_TO_L1,
    ] {
        prices[sys].item = CVM_FREE;
    }
    prices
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
        pc: 0,
        count: 0,
        builtins: [CVM_NONE; CVM_ENTRY_BUILTINS],
    };
    let args = [word(42)];
    let prices = no_syscalls();
    let rules = rules(&prices);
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
            host: ptr::null(), // this contract asks nothing
            code: CvmCode {
                image: class,
                metering: CVM_BY_GAS,
                shown: 0, // like most classes
            },
            class_hash: word(100),
            mode: CVM_EXECUTE,
            kind: CVM_EXTERNAL,
            selector: entry.selector,
            caller: word(0),
            contract: word(1),
            args: args.as_ptr(),
            count: args.len(),
            gas: 11_000,
            steps: 0,           // only for classes metered by steps
            block: ptr::null(), // and nothing about block
            tx: ptr::null(),    // or transaction
            flags: 0,
            seed: [0; 32],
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
