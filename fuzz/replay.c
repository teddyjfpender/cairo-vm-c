/* Run saved inputs through one target, for compilers without libFuzzer.
 * With -r N, run N reproducible random inputs instead. */
#include "input.h"

int main(int argc, char **argv)
{
    static unsigned char data[8192];
    unsigned long seed, n, i;
    size_t size;
    FILE *f;
    int k;
    if (argc == 3 && !strcmp(argv[1],"-r")) {
        n = strtoul(argv[2],NULL,10);
        seed = 1;
        for (; n-- > 0;) {
            size = 16 + mix(&seed)%2000;
            for (i = 0; i < size; ++i) data[i] = (unsigned char)mix(&seed);
            LLVMFuzzerTestOneInput(data,size);
        }
        return 0;
    }
    for (k = 1; k < argc; ++k) {
        f = fopen(argv[k],"rb");
        if (!f) { perror(argv[k]); return 2; }
        size = fread(data,1,sizeof data,f);
        fclose(f);
        LLVMFuzzerTestOneInput(data,size);
    }
    return 0;
}
