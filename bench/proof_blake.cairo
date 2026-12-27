%builtins output

from starkware.cairo.common.registers import get_fp_and_pc, get_label_location

// The compiler does not know the two BLAKE2s instructions, so they are data.
// They read the state at [fp - 6], the block at [fp - 5] and the number of
// bytes at [fp - 4]. The result goes to [[ap]].
func compress(state: felt*, block: felt*, bytes: felt, result: felt*) {
    [ap] = [fp - 3];
    dw 0x880b7ffb7ffa7ffc;
    ret;
}

func finish(state: felt*, block: felt*, bytes: felt, result: felt*) {
    [ap] = [fp - 3];
    dw 0x1080b7ffb7ffa7ffc;
    ret;
}

// BLAKE2s of 128 bytes, the words 0 to 31 in order. The digest is public.
func main{output_ptr: felt*}() {
    alloc_locals;
    local middle: (felt, felt, felt, felt, felt, felt, felt, felt);
    let (__fp__, _) = get_fp_and_pc();
    let (state) = get_label_location(initial);
    let (block) = get_label_location(message);
    compress(state=state, block=block, bytes=64, result=cast(&middle, felt*));
    let (block) = get_label_location(message);
    let (__fp__, _) = get_fp_and_pc();
    finish(state=cast(&middle, felt*), block=block + 16, bytes=128, result=output_ptr);
    let output_ptr = output_ptr + 8;
    return ();

    initial:
    dw 0x6b08e647;
    dw 0xbb67ae85;
    dw 0x3c6ef372;
    dw 0xa54ff53a;
    dw 0x510e527f;
    dw 0x9b05688c;
    dw 0x1f83d9ab;
    dw 0x5be0cd19;

    message:
    dw 0;
    dw 1;
    dw 2;
    dw 3;
    dw 4;
    dw 5;
    dw 6;
    dw 7;
    dw 8;
    dw 9;
    dw 10;
    dw 11;
    dw 12;
    dw 13;
    dw 14;
    dw 15;
    dw 16;
    dw 17;
    dw 18;
    dw 19;
    dw 20;
    dw 21;
    dw 22;
    dw 23;
    dw 24;
    dw 25;
    dw 26;
    dw 27;
    dw 28;
    dw 29;
    dw 30;
    dw 31;
}
