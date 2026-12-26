%builtins output

// Public output exercises the builtin return pointer and sparse relocation.
func recur(n: felt, x: felt, y: felt) -> (left: felt, right: felt) {
    if (n == 0) {
        return (left=x, right=y);
    }
    tempvar next = x * x + y;
    return recur(n=n - 1, x=y, y=next);
}

func main{output_ptr: felt*}() {
    let (left, right) = recur(256, 2, 3);
    assert [output_ptr] = left;
    assert [output_ptr + 1] = right;
    let output_ptr = output_ptr + 2;
    return ();
}
