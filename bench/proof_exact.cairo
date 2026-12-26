// The first visit to __end__ occurs after exactly eight instructions.
func main() {
    tempvar x = 6;
    tempvar y = x * 7;
    assert y = 42;
    tempvar z = y + 1;
    assert z = 43;
    return ();
}
