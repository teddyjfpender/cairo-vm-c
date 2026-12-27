%builtins output

// A program may write code and call it. Then a row of the trace has its pc
// outside of the program. Here the code is one ret in the output segment.
func main{output_ptr: felt*}() {
    assert [output_ptr] = 0x208b7fff7fff7ffe;
    call abs output_ptr;
    // The output has a hole, which is a public cell without a value.
    assert [output_ptr + 2] = 5;
    let output_ptr = output_ptr + 3;
    return ();
}
