%builtins output

// The extended field of STWO: four numbers below 2**31 - 1 in one felt, 36 bits
// apart. The compiler does not know the instructions, so they are data. Each
// ends with ap++. Here a is [fp - 4] and b is [fp - 3].

// [ap] = a + b.
func add(a: felt, b: felt) -> (res: felt) {
    dw 0x1c82a7ffd7ffc8000;
    ret;
}

// [ap] = a * b.
func mul(a: felt, b: felt) -> (res: felt) {
    dw 0x1c84a7ffd7ffc8000;
    ret;
}

// a = b + [ap], so the VM has to subtract.
func sub(a: felt, b: felt) -> (res: felt) {
    dw 0x1c83380007ffd7ffc;
    ret;
}

// a = [ap] + b, the same with the other operand missing.
func sub_left(a: felt, b: felt) -> (res: felt) {
    dw 0x1c8297ffd80007ffc;
    ret;
}

// a = b * [ap], so the VM has to divide.
func div(a: felt, b: felt) -> (res: felt) {
    dw 0x1c85380007ffd7ffc;
    ret;
}

// [ap] = a + (9, 8, 7, 6), with a at [fp - 3].
func add_constant(a: felt) -> (res: felt) {
    dw 0x1c82680017ffd8000;
    dw 1947111321983616926079573395767305;
    ret;
}

// (1, 2, 3, 4) and (-1, 5, -2, 7).
const A = 1298074214647874006581370456899585;
const B = 2281771080396645823245802578903038;

func main{output_ptr: felt*}() {
    let (res) = add(a=A, b=B);
    assert output_ptr[0] = res;
    let (res) = mul(a=A, b=B);
    assert output_ptr[1] = res;
    let (res) = sub(a=A, b=B);
    assert output_ptr[2] = res;
    let (res) = sub_left(a=A, b=B);
    assert output_ptr[3] = res;
    let (res) = div(a=A, b=B);
    assert output_ptr[4] = res;
    let (res) = add_constant(a=A);
    assert output_ptr[5] = res;
    let output_ptr = output_ptr + 6;
    return ();
}
