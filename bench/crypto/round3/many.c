/* Paired timing helper for many.py. Link as a separate translation unit
 * so each trial crosses the same public byte API as a C application. */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include "digest.h"

double time_many(int kind, int batch, unsigned char *const out[], size_t out_len,
                 const unsigned char *const in[], size_t len, size_t count,
                 size_t repetitions)
{
    struct timespec begin, end;
    size_t i, j;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&begin)) return -1;
    for (i = 0; i < repetitions; ++i) {
        if (batch) {
            if (kind == 0) cvm_sha3_256_many(out,in,len,count);
            else if (kind == 1) cvm_shake128_many(out,out_len,in,len,count);
            else cvm_shake256_many(out,out_len,in,len,count);
        } else if (kind == 0) {
            for (j = 0; j < count; ++j) cvm_sha3_256(out[j],in[j],len);
        } else if (kind == 1) {
            for (j = 0; j < count; ++j) cvm_shake128(out[j],out_len,in[j],len);
        } else {
            for (j = 0; j < count; ++j) cvm_shake256(out[j],out_len,in[j],len);
        }
    }
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&end)) return -1;
    return ((end.tv_sec-begin.tv_sec)*1e9 + (end.tv_nsec-begin.tv_nsec))/repetitions;
}
