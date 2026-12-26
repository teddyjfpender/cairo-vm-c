%builtins output

// Write the same checked witness through the public output segment.
func main{output_ptr: felt*}() {
    tempvar x = 6;
    tempvar y = x * 7;
    assert y = 42;
    assert [output_ptr] = y;
    let output_ptr = output_ptr + 1;
    return ();
}
