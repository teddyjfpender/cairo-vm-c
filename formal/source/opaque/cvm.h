#ifndef CVM_H
#define CVM_H

#include <stddef.h>

/* Only the whole-object operations of src/repeat.c are available.
 * This declaration deliberately supplies no field or function contracts. */
struct Cell;
typedef struct Cell CvmValue;

#endif
