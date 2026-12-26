// Read the witness through a large negative offset, then restore ap.
// All populated stack cells remain contiguous.
func main() {
    tempvar marker = 42;
    ap += 300;
    assert [ap - 301] = 42;
    ap += -300;
    return ();
}
