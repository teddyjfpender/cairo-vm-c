// Hint-free Cairo 0 recurrence. The harness calls this function directly.
// Seed the first two terms with 2 and 3. All operations are in the Cairo field.
func recur(n: felt, x: felt, y: felt) -> (left: felt, right: felt) {
    if (n == 0) {
        return (left=x, right=y);
    }
    tempvar next = x * x + y;
    return recur(n=n - 1, x=y, y=next);
}
