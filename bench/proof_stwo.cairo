%builtins output pedersen range_check bitwise ec_op poseidon range_check96 add_mod mul_mod

from starkware.cairo.common.cairo_builtins import (
    BitwiseBuiltin,
    EcOpBuiltin,
    HashBuiltin,
    ModBuiltin,
    PoseidonBuiltin,
    UInt384,
)
from starkware.cairo.common.poseidon_state import PoseidonBuiltinState
from starkware.cairo.common.registers import get_label_location

// Every builtin that the STWO layouts have. Most results are never read, so
// they are holes when the program stops, and somebody has to fill them.
// n hashes, none of them read.
func hashes(at: HashBuiltin*, n: felt) {
    if (n == 0) {
        return ();
    }
    assert at.x = n;
    assert at.y = n * n;
    return hashes(at=at + HashBuiltin.SIZE, n=n - 1);
}

func gate(at: ModBuiltin*, values: UInt384*, offsets: felt*, n: felt) {
    assert [at] = ModBuiltin(
        p=UInt384(d0=7, d1=0, d2=0, d3=0), values_ptr=values, offsets_ptr=offsets, n=n
    );
    return ();
}

func main{
    output_ptr: felt*,
    pedersen_ptr: HashBuiltin*,
    range_check_ptr: felt,
    bitwise_ptr: BitwiseBuiltin*,
    ec_op_ptr: EcOpBuiltin*,
    poseidon_ptr: PoseidonBuiltin*,
    range_check96_ptr: felt*,
    add_mod_ptr: ModBuiltin*,
    mul_mod_ptr: ModBuiltin*,
}() {
    alloc_locals;

    // 17 instances: one more than the smallest segment. One result is read.
    hashes(at=pedersen_ptr, n=17);
    assert output_ptr[0] = pedersen_ptr[3].result;
    let pedersen_ptr = pedersen_ptr + 17 * HashBuiltin.SIZE;

    assert [range_check_ptr] = 0;
    assert [range_check_ptr + 1] = 2 ** 128 - 1;
    let range_check_ptr = range_check_ptr + 2;

    // The first result is read, then none, then only the last.
    assert bitwise_ptr[0].x = 12;
    assert bitwise_ptr[0].y = 10;
    assert output_ptr[1] = bitwise_ptr[0].x_and_y;
    assert bitwise_ptr[1].x = 2 ** 250 + 5;
    assert bitwise_ptr[1].y = 3;
    assert bitwise_ptr[2].x = 2 ** 100;
    assert bitwise_ptr[2].y = 1;
    assert output_ptr[2] = bitwise_ptr[2].x_or_y;
    let bitwise_ptr = bitwise_ptr + 3 * BitwiseBuiltin.SIZE;

    // Two public points of the Pedersen hash. The result is not read.
    assert ec_op_ptr.p.x = 2089986280348253421170679821480865132823066470938446095505822317253594081284;
    assert ec_op_ptr.p.y = 1713931329540660377023406109199410414810705867260802078187082345529207694986;
    assert ec_op_ptr.q.x = 996781205833008774514500082376783249102396023663454813447423147977397232763;
    assert ec_op_ptr.q.y = 1668503676786377725805489344771023921079126552019160156920634619255970485781;
    assert ec_op_ptr.m = 34;
    let ec_op_ptr = ec_op_ptr + EcOpBuiltin.SIZE;

    // Only the middle word of the second result is read.
    assert poseidon_ptr[0].input = PoseidonBuiltinState(s0=1, s1=2, s2=3);
    assert poseidon_ptr[1].input = PoseidonBuiltinState(s0=0, s1=0, s2=0);
    assert output_ptr[3] = poseidon_ptr[1].output.s1;
    let poseidon_ptr = poseidon_ptr + 2 * PoseidonBuiltin.SIZE;
    let output_ptr = output_ptr + 4;

    // 5 + 4 = 2, 5 * 4 = 6 and 6 * 4 = 3, all of them modulo 7.
    let values = cast(range_check96_ptr, UInt384*);
    assert values[0] = UInt384(d0=5, d1=0, d2=0, d3=0);
    assert values[1] = UInt384(d0=4, d1=0, d2=0, d3=0);
    assert values[2] = UInt384(d0=2, d1=0, d2=0, d3=0);
    assert values[3] = UInt384(d0=6, d1=0, d2=0, d3=0);
    assert values[4] = UInt384(d0=3, d1=0, d2=0, d3=0);
    let range_check96_ptr = range_check96_ptr + 5 * UInt384.SIZE;
    let (table) = get_label_location(gates);
    local offsets: felt* = table;
    gate(at=add_mod_ptr, values=values, offsets=offsets, n=1);
    gate(at=mul_mod_ptr, values=values, offsets=offsets + 3, n=2);
    gate(at=mul_mod_ptr + ModBuiltin.SIZE, values=values, offsets=offsets + 6, n=1);
    let add_mod_ptr = add_mod_ptr + ModBuiltin.SIZE;
    let mul_mod_ptr = mul_mod_ptr + 2 * ModBuiltin.SIZE;
    return ();

    // Where the operands and the result of each gate are.
    gates:
    dw 0;
    dw 4;
    dw 8;
    dw 0;
    dw 4;
    dw 12;
    dw 12;
    dw 4;
    dw 16;
}
