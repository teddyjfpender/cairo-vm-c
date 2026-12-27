//! A contract that does what its arguments say, so that one class can make any tree
//! of calls. The reference makes scripts for it, and tests/play.c runs them on the C VM.
#[starknet::contract(account)]
mod Play {
    use core::blake::blake2s_compress;
    use core::dict::Felt252Dict;
    use core::pedersen::pedersen;
    use core::poseidon::hades_permutation;
    use core::sha256::compute_sha256_byte_array;
    use core::sha512::compute_sha512_byte_array;
    use starknet::secp256_trait::{Secp256PointTrait, Secp256Trait};
    use starknet::secp256k1::Secp256k1Point;
    use starknet::secp256r1::Secp256r1Point;
    use starknet::syscalls::{
        call_contract_syscall, deploy_syscall, emit_event_syscall, get_block_hash_syscall,
        get_class_hash_at_syscall, keccak_syscall, library_call_syscall, meta_tx_v0_syscall,
        replace_class_syscall, send_message_to_l1_syscall, storage_read_syscall,
        storage_write_syscall,
    };
    use starknet::{SyscallResult, SyscallResultTrait, get_caller_address, get_contract_address};

    #[storage]
    struct Storage {}

    #[constructor]
    fn constructor(ref self: ContractState, script: Array<felt252>) {
        perform(script.span());
    }

    #[external(v0)]
    fn play(ref self: ContractState, script: Array<felt252>) -> Array<felt252> {
        perform(script.span())
    }

    #[external(v0)]
    fn __validate__(ref self: ContractState, script: Array<felt252>) -> Array<felt252> {
        perform(script.span())
    }

    #[external(v0)]
    fn __execute__(ref self: ContractState, script: Array<felt252>) -> Array<felt252> {
        perform(script.span())
    }

    /// Each line is a number and its arguments. "script" is a length and a script.
    fn perform(mut script: Span<felt252>) -> Array<felt252> {
        let mut out = array![];
        while let Some(what) = script.pop_front() {
            match *what {
                0 => core::panics::panic(array![word(ref script), 'and more']),
                1 => { // read: key
                    let key = word(ref script).try_into().unwrap();
                    out.append(storage_read_syscall(0, key).unwrap_syscall());
                },
                2 => { // write: key, value
                    let key = word(ref script).try_into().unwrap();
                    storage_write_syscall(0, key, word(ref script)).unwrap_syscall();
                },
                3 => { // event: number of keys, of data
                    let keys = many(ref script);
                    emit_event_syscall(keys, many(ref script)).unwrap_syscall();
                },
                4 => { // message: receiver, length
                    let to = word(ref script);
                    send_message_to_l1_syscall(to, many(ref script)).unwrap_syscall();
                },
                5 => { // call: contract, script
                    let to = word(ref script).try_into().unwrap();
                    let inner = nested(ref script);
                    caught(call_contract_syscall(to, selector!("play"), inner), ref out);
                },
                6 => { // library call: class, script
                    let class = word(ref script).try_into().unwrap();
                    let inner = nested(ref script);
                    caught(library_call_syscall(class, selector!("play"), inner), ref out);
                },
                7 => { // deploy: class, salt, from zero, script
                    let class = word(ref script).try_into().unwrap();
                    let salt = word(ref script);
                    let from_zero = word(ref script) != 0;
                    let inner = nested(ref script);
                    let (at, _) = deploy_syscall(class, salt, inner, from_zero).unwrap_syscall();
                    out.append(at.into());
                },
                8 => replace_class_syscall(word(ref script).try_into().unwrap()).unwrap_syscall(),
                9 => { // class: contract
                    let at = word(ref script).try_into().unwrap();
                    out.append(get_class_hash_at_syscall(at).unwrap_syscall().into());
                },
                10 => { // Keccak: number of 64-bit words
                    let mut input = array![];
                    let n: u64 = word(ref script).try_into().unwrap();
                    for i in 0..n {
                        input.append(i * 0x123456789);
                    }
                    match keccak_syscall(input.span()) {
                        Ok(hash) => hash.serialize(ref out),
                        Err(why) => out.append_span(why.span()),
                    }
                },
                11 => compute_sha256_byte_array(@bytes(ref script)).span().serialize(ref out),
                12 => compute_sha512_byte_array(@bytes(ref script)).span().serialize(ref out),
                13 => { // block hash: number
                    match get_block_hash_syscall(word(ref script).try_into().unwrap()) {
                        Ok(hash) => out.append(hash),
                        Err(why) => out.append_span(why.span()),
                    }
                },
                14 => { // who am I
                    out.append(get_caller_address().into());
                    out.append(get_contract_address().into());
                },
                15 => { // meta transaction: contract, script
                    let to = word(ref script).try_into().unwrap();
                    let inner = nested(ref script);
                    let signature = array![7, 8].span();
                    caught(
                        meta_tx_v0_syscall(to, selector!("__execute__"), inner, signature), ref out,
                    );
                },
                16 => curve::<Secp256k1Point>(ref script, ref out),
                17 => curve::<Secp256r1Point>(ref script, ref out),
                18 => { // dictionary: number of keys
                    let mut dict: Felt252Dict<u64> = Default::default();
                    let n: u64 = word(ref script).try_into().unwrap();
                    for i in 0..n {
                        dict.insert(i.into(), i);
                    }
                    out.append(dict.get(1).into());
                },
                19 => { // lists: their number, and the length of a long one
                    let short = number(ref script);
                    let mut cells = 0;
                    for i in 0..short {
                        cells += pair(i).len();
                    }
                    out.append(cells.into());
                    let end = number(ref script);
                    let mut long = array![];
                    for i in 0..end {
                        long.append(i);
                    }
                    out.append(long.len().into());
                },
                20 => { // builtins: how often each
                    let mut hash = 1;
                    for _ in 0..number(ref script) {
                        hash = pedersen(hash, 2);
                    }
                    out.append(hash);
                    for _ in 0..number(ref script) {
                        let (x, _, _) = hades_permutation(hash, 2, 3);
                        hash = x;
                    }
                    out.append(hash);
                    let mut state = BoxTrait::new([1, 2, 3, 4, 5, 6, 7, 8]);
                    let block = BoxTrait::new([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16]);
                    for i in 0..number(ref script) {
                        state = blake2s_compress(state, i, block);
                    }
                    let [x, _, _, _, _, _, _, _] = state.unbox();
                    out.append(x.into());
                    let mut bits: u128 = 0x123456789;
                    for i in 0..number(ref script) {
                        bits = bits ^ i.into();
                    }
                    out.append(bits.into());
                },
                _ => core::panic_with_felt252('no such line'),
            }
        }
        out
    }

    /// Not inline, or the compiler would leave the lists away.
    #[inline(never)]
    fn pair(i: u32) -> Array<u32> {
        array![i, i]
    }

    fn number(ref script: Span<felt252>) -> u32 {
        word(ref script).try_into().unwrap()
    }

    fn word(ref script: Span<felt252>) -> felt252 {
        *script.pop_front().expect('the script is too short')
    }

    /// n felts that differ.
    fn many(ref script: Span<felt252>) -> Span<felt252> {
        let n = number(ref script);
        let mut list = array![];
        for i in 0..n {
            list.append(0x100 + i.into());
        }
        list.span()
    }

    /// The same list with its length before it, as an argument.
    fn nested(ref script: Span<felt252>) -> Span<felt252> {
        let n = number(ref script);
        let mut inner = array![n.into()];
        for _ in 0..n {
            inner.append(word(ref script));
        }
        inner.span()
    }

    fn bytes(ref script: Span<felt252>) -> ByteArray {
        let n = number(ref script);
        let mut bytes = "";
        for i in 0..n {
            bytes.append_byte((i % 251).try_into().unwrap());
        }
        bytes
    }

    /// 1 and the result, or 0 and the reason.
    fn caught(result: SyscallResult<Span<felt252>>, ref out: Array<felt252>) {
        match result {
            Ok(result) => {
                out.append(1);
                result.serialize(ref out);
            },
            Err(why) => {
                out.append(0);
                why.serialize(ref out);
            },
        }
    }

    /// Whether the odd y is wanted, and a factor. Every curve syscall, also where there
    /// is no point and at infinity: five felts for each answer that has a point.
    fn curve<
        P, +Drop<P>, +Copy<P>, impl New: Secp256Trait<P>, impl Point: Secp256PointTrait<P>,
    >(
        ref script: Span<felt252>, ref out: Array<felt252>,
    ) {
        let odd = word(ref script) != 0;
        let factor: u256 = word(ref script).into();
        let base = New::get_generator_point();
        show(Some(base), ref out);
        let (x, _) = Point::get_coordinates(base).unwrap_syscall();
        let mirrored = New::secp256_ec_get_point_from_x_syscall(x, odd).unwrap_syscall();
        show(mirrored, ref out);
        let sum = Point::add(base, mirrored.unwrap()).unwrap_syscall();
        show(Some(sum), ref out);
        let product = Point::mul(base, factor).unwrap_syscall();
        show(Some(product), ref out);
        show(Some(Point::add(sum, product).unwrap_syscall()), ref out);
        show(New::secp256_ec_new_syscall(1, 1).unwrap_syscall(), ref out);
        show(New::secp256_ec_get_point_from_x_syscall(5, odd).unwrap_syscall(), ref out);
        show(New::secp256_ec_new_syscall(0, 0).unwrap_syscall(), ref out);
    }

    fn show<P, +Drop<P>, impl Point: Secp256PointTrait<P>>(
        point: Option<P>, ref out: Array<felt252>,
    ) {
        out.append(point.is_some().into());
        let at = match point {
            Some(point) => Point::get_coordinates(point).unwrap_syscall(),
            None => (0, 0),
        };
        at.serialize(ref out);
    }
}
