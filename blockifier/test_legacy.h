#ifndef BF_TEST_LEGACY_H
#define BF_TEST_LEGACY_H
#include "engine.h"

/* These fixtures have no error_message ranges. ABI 3 asks for them
 * between the entry points and the result. */
static CvmError compile_fixture(const CvmEngine *engine, const Felt *words, size_t n,
                                const CvmLegacyHint *hints, size_t nh,
                                const CvmEntry *entries, size_t ne,
                                CvmClass **image, CvmClassError *error)
{
    return cvm_legacy_compile(engine,words,n,hints,nh,entries,ne,
#if CVM_ABI_VERSION >> 16 == 3
                              NULL,0,
#elif CVM_ABI_VERSION >> 16 != 2
#error check the legacy class compiler for this VM version
#endif
                              image,error);
}
#endif
