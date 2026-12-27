/* Reuse the complete VM, output checks and clocks of hash_calls.c.
 * Vary only the batch length and the repetitions for each total. */
#define main standard_hash_calls
#include "../hash_calls.c"
#undef main

int main(int argc, char **argv)
{
    static const int widths[] = {1, 2, 3, 4, 5, 6, 8, 15, 16, 17, 20, 32, 1024};
    size_t i;

    if (argc != 2)
        return 2;
    rng = strtoul(argv[1], NULL, 0);
    for (i = 0; i < sizeof widths / sizeof widths[0]; ++i) {
        int n = widths[i];
        vm(n, 8192/n, 0);
        if (n > 1)
            vm(n, 8192/n, 2);
        hash(n, 0, 32768/n);
        mixed(n, 0, 512/n+1);
    }
    return 0;
}
