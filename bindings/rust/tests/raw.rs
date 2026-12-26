//! The Rust side of the interface is the C side, and a callback crosses it.
use cairo_vm_c::raw::*;
use std::{
    ffi::{c_int, c_void, CStr},
    io::Write,
    process::{Command, Stdio},
    ptr,
};

/// Let the C compiler check every size, offset and constant against the headers
/// of this checkout.
#[test]
fn layouts_match_the_header() {
    let mut cc = Command::new(std::env::var_os("CC").unwrap_or_else(|| "cc".into()))
        .args(["-std=c89", "-pedantic-errors", "-I../../include"])
        .args(["-x", "c", "-fsyntax-only", "-"])
        .stdin(Stdio::piped())
        .spawn()
        .unwrap();
    let mut c = cc.stdin.take().unwrap();
    writeln!(c, "#include <stddef.h>\n#include \"engine.h\"").unwrap();
    for (name, size, fields) in LAYOUTS {
        writeln!(
            c,
            "typedef char size_{name}[sizeof({name}) == {size} ? 1 : -1];"
        )
        .unwrap();
        for (field, offset) in *fields {
            writeln!(
                c,
                "typedef char at_{name}_{field}[offsetof({name},{field}) == {offset} ? 1 : -1];"
            )
            .unwrap();
        }
    }
    for (name, value) in CONSTANTS {
        writeln!(
            c,
            "typedef char is_{name}[(CvmWord){name} == {value}UL ? 1 : -1];"
        )
        .unwrap();
    }
    writeln!(
        c,
        "typedef char cell[sizeof(CvmValue) == {} ? 1 : -1];",
        size_of::<CvmValue>()
    )
    .unwrap();
    drop(c);
    assert!(cc.wait().unwrap().success());
}

unsafe extern "C" fn storage(
    context: *mut c_void,
    contract: *const Felt,
    key: *const Felt,
    value: *mut Felt,
) -> c_int {
    // SAFETY: the test passes a counter, the library valid felts.
    unsafe {
        *context.cast::<u32>() += 1;
        (*value) = Felt {
            limb: [(*contract).limb[0] + (*key).limb[0], 0, 0, 0],
        };
    }
    CVM_HOST_OK
}

#[test]
fn a_contract_reads_a_slot() {
    let word = |n| Felt { limb: [n, 0, 0, 0] };
    let mut code = [
        0x480680017fff8000,
        0,
        0x400280007ffb7fff, // system[0] = StorageRead
        0x400380017ffb7ffa, // system[1] = gas
        0x480680017fff8000,
        0,
        0x400280027ffb7fff, // domain
        0x480280007ffc8000,
        0x400280037ffb7fff, // key = args[0]
        0x480280047ffb8000, // the gas left, after the syscall
        0x482680017ffb8000,
        7, // syscall pointer
        0x480680017fff8000,
        0, // success
        0x482680017ffb8000,
        6,
        0x482680017ffb8000,
        7, // the value
        0x208b7fff7fff7ffe,
    ]
    .map(word);
    code[1].limb = [0x7261676552656164, 0x53746f, 0, 0];
    let mut hint = CvmHint {
        pc: 9,
        kind: CVM_SYSCALL,
        ..Default::default()
    };
    hint.args[0].kind = CVM_ADD_IMM;
    hint.args[0].a = CvmRef { fp: 1, offset: -5 };
    let entry = CvmEntry {
        selector: word(0),
        kind: CVM_EXTERNAL,
        pc: 0,
        count: 0,
        builtins: [CVM_NONE; CVM_ENTRY_BUILTINS],
    };
    let mut prices = [CvmPrice {
        base: 24_070,
        item: 0,
    }; CVM_SYS_COUNT];
    for sys in [
        CVM_SYS_DEPLOY,
        CVM_SYS_KECCAK,
        CVM_SYS_META_TX_V0,
        CVM_SYS_SEND_MESSAGE_TO_L1,
    ] {
        prices[sys].item = 600;
    }
    let rules = CvmRules {
        syscalls: prices.as_ptr(),
        syscall_count: prices.len(),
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
        max_events: 1000,
        block_hash_lag: 10,
        validate_block_unit: 100,
        validate_time_unit: 3600,
        call_execute: CVM_FORBIDDEN,
        validate_deploy: CVM_FORBIDDEN,
        any_l1_address: CVM_FORBIDDEN,
    };
    let mut asked = 0_u32;
    let host = CvmCallbacks {
        context: ptr::from_mut(&mut asked).cast(),
        storage: Some(storage),
        ..Default::default()
    };
    let args = [word(5)];
    let mut receipt = CvmReceipt::default();
    let (mut engine, mut class, mut worker) = (ptr::null_mut(), ptr::null_mut(), ptr::null_mut());
    // SAFETY: as in the example.
    unsafe {
        assert_eq!(cvm_abi_version(), CVM_ABI_VERSION);
        assert_eq!(cvm_engine_create(CVM_ABI_VERSION, 0, &mut engine), CVM_OK);
        let made = cvm_class_compile(
            engine,
            code.as_ptr(),
            code.len(),
            &hint,
            1,
            &entry,
            1,
            &mut class,
        );
        assert_eq!(made, CVM_OK);
        assert_eq!(cvm_worker_create(engine, ptr::null(), &mut worker), CVM_OK);
        let mut request = CvmRequest {
            rules: &rules,
            host: &host,
            code: CvmCode {
                image: class,
                metering: CVM_BY_GAS,
                tx: ptr::null(),
            },
            class_hash: word(0),
            mode: CVM_EXECUTE,
            kind: CVM_EXTERNAL,
            selector: word(0),
            caller: word(0),
            contract: word(100),
            args: args.as_ptr(),
            count: 1,
            gas: 30_000,
            steps: 0,
            block: ptr::null(),
            tx: ptr::null(),
            flags: 0,
            seed: [0; 32],
        };
        let status = cvm_worker_call(worker, &request, &mut receipt);
        assert_eq!(
            (status, receipt.failure.reason),
            (CVM_RETURNED, CVM_WHY_NOTHING)
        );
        assert_eq!(
            (receipt.result_count, (*receipt.result).limb),
            (1, word(105).limb)
        );
        assert_eq!(receipt.gas_used, 10_000 + 14_070);
        assert_eq!(
            (receipt.access_count, (*receipt.accesses).kind),
            (1, CVM_ACCESS_READ)
        );
        let reads = *receipt.total.syscalls.add(CVM_SYS_STORAGE_READ);
        assert_eq!((reads.count, (*cvm_call_at(worker, 0)).own.steps), (1, 13));
        // A mistake has a name.
        request.mode = 0;
        assert_eq!(
            cvm_worker_call(worker, &request, &mut receipt),
            CVM_BAD_REQUEST
        );
        assert_eq!(CStr::from_ptr(receipt.failure.field), c"mode");
        cvm_worker_destroy(worker);
        cvm_class_destroy(class);
        cvm_engine_destroy(engine);
    }
    assert_eq!(asked, 1);
}
