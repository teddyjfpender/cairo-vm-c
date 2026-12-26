%builtins output pedersen range_check bitwise

// Add a disjoint set of permission bits and commit the new mask.
func grant{pedersen_ptr: felt*, range_check_ptr: felt*, bitwise_ptr: felt*}(
    mask: felt, add: felt, previous: felt
) -> (updated: felt, commitment: felt) {
    assert [bitwise_ptr] = mask;
    assert [bitwise_ptr + 1] = add;
    tempvar overlap = [bitwise_ptr + 2];
    tempvar changed = [bitwise_ptr + 3];
    tempvar updated = [bitwise_ptr + 4];
    assert overlap = 0;
    assert changed = updated;
    let bitwise_ptr = bitwise_ptr + 5;

    assert [range_check_ptr] = updated;
    let range_check_ptr = range_check_ptr + 1;
    assert [pedersen_ptr] = previous;
    assert [pedersen_ptr + 1] = updated;
    tempvar commitment = [pedersen_ptr + 2];
    let pedersen_ptr = pedersen_ptr + 3;
    return (updated=updated, commitment=commitment);
}

func main{output_ptr: felt*, pedersen_ptr: felt*, range_check_ptr: felt*, bitwise_ptr: felt*}() {
    let (first, h1) = grant(0, 5, 0);
    let (second, h2) = grant(first, 10, h1);
    let (last, h3) = grant(second, 48, h2);
    assert [output_ptr] = last;
    assert [output_ptr + 1] = h3;
    let output_ptr = output_ptr + 2;
    return ();
}
