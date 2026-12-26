/* Run saved inputs through one target, for compilers without libFuzzer.
 * With -r N, run N reproducible random inputs instead, or with -r N FIRST
 * those from number FIRST on. */
#include "input.h"

int main(int argc, char **argv)
{
    static unsigned char data[8192];
    unsigned long seed, first, n, i, few;
    size_t size;
    FILE *f;
    int k;
    if (argc > 2 && !strcmp(argv[1],"-r")) {
        n = strtoul(argv[2],NULL,10);
        first = argc > 3 ? strtoul(argv[3],NULL,10) : 0;
        for (; n-- > 0; ++first) {
            seed = first;
            seed = mix(&seed);
            size = 16 + mix(&seed)%2000;
            /* Few different bytes make few kinds of choices, in new mixes. */
            few = 1 + mix(&seed)%64;
            for (i = 0; i < size; ++i)
                data[i] = i < few || mix(&seed)%4 == 0 ? (unsigned char)mix(&seed) : data[mix(&seed)%i];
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
