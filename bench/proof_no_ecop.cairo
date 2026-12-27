%builtins output pedersen range_check bitwise poseidon range_check96 add_mod mul_mod

from starkware.cairo.common.cairo_builtins import (
    BitwiseBuiltin,
    HashBuiltin,
    ModBuiltin,
    PoseidonBuiltin,
    UInt384,
)
from starkware.cairo.common.poseidon_state import PoseidonBuiltinState
from starkware.cairo.common.registers import get_label_location

// Every builtin of the layout stwo_no_ecop. It lacks ec_op, so each segment after
// bitwise has another number than in all_cairo_stwo.
// n instances, none of their results read.
func masks(at: BitwiseBuiltin*, n: felt) {
    if (n == 0) {
        return ();
    }
    assert at.x = n * 2 ** 200 + 6;
    assert at.y = n + 2 ** 200;
    return masks(at=at + BitwiseBuiltin.SIZE, n=n - 1);
}

func main{
    output_ptr: felt*,
    pedersen_ptr: HashBuiltin*,
    range_check_ptr: felt,
    bitwise_ptr: BitwiseBuiltin*,
    poseidon_ptr: PoseidonBuiltin*,
    range_check96_ptr: felt*,
    add_mod_ptr: ModBuiltin*,
    mul_mod_ptr: ModBuiltin*,
}() {
    alloc_locals;

    // The first hash is read, the second is not.
    assert pedersen_ptr[0].x = 1;
    assert pedersen_ptr[0].y = 2;
    assert pedersen_ptr[1].x = pedersen_ptr[0].result;
    assert pedersen_ptr[1].y = 3;
    assert output_ptr[0] = pedersen_ptr[0].result;
    let pedersen_ptr = pedersen_ptr + 2 * HashBuiltin.SIZE;

    assert [range_check_ptr] = 2 ** 127;
    let range_check_ptr = range_check_ptr + 1;

    // 17 instances: one more than the smallest segment.
    masks(at=bitwise_ptr, n=17);
    let bitwise_ptr = bitwise_ptr + 17 * BitwiseBuiltin.SIZE;

    assert poseidon_ptr[0].input = PoseidonBuiltinState(s0=4, s1=5, s2=6);
    assert output_ptr[1] = poseidon_ptr[0].output.s2;
    assert poseidon_ptr[1].input = PoseidonBuiltinState(s0=7, s1=8, s2=9);
    let poseidon_ptr = poseidon_ptr + 2 * PoseidonBuiltin.SIZE;
    let output_ptr = output_ptr + 2;

    // 9 + 8 = 6 and 9 * 8 = 6, both modulo 11.
    let values = cast(range_check96_ptr, UInt384*);
    assert values[0] = UInt384(d0=9, d1=0, d2=0, d3=0);
    assert values[1] = UInt384(d0=8, d1=0, d2=0, d3=0);
    assert values[2] = UInt384(d0=6, d1=0, d2=0, d3=0);
    let range_check96_ptr = range_check96_ptr + 3 * UInt384.SIZE;
    let (table) = get_label_location(gate);
    let p = UInt384(d0=11, d1=0, d2=0, d3=0);
    assert [add_mod_ptr] = ModBuiltin(p=p, values_ptr=values, offsets_ptr=table, n=1);
    assert [mul_mod_ptr] = ModBuiltin(p=p, values_ptr=values, offsets_ptr=table, n=1);
    let add_mod_ptr = add_mod_ptr + ModBuiltin.SIZE;
    let mul_mod_ptr = mul_mod_ptr + ModBuiltin.SIZE;
    return ();

    // Where the operands and the result of both gates are.
    gate:
    dw 0;
    dw 4;
    dw 8;
}
