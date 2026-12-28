#ifndef READ_CLASS_H
#define READ_CLASS_H
/* From examples/ of cairo-vm-c, which is made to be copied. Load a class from a
 * file without a JSON parser, for the tests. casm.py makes the
 * file from the CASM that Scarb writes. */
#include "engine.h"
#include <stdio.h>

/* NULL if it cannot be loaded, and *why says so. Destroy it when you are done. */
CvmClass *read_class(FILE *f, const CvmEngine *engine, const char **why);
#endif
