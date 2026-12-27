#ifndef READ_CLASS_H
#define READ_CLASS_H
/* Load a class from a file without a JSON parser. tools/casm_text.py makes the
 * file from the CASM that Scarb writes. */
#include "engine.h"
#include <stdio.h>

/* NULL if it cannot be loaded, and *why says so. Destroy it when you are done. */
CvmClass *read_class(FILE *f, const CvmEngine *engine, const char **why);
#endif
