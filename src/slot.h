#ifndef CVM_SLOT_H
#define CVM_SLOT_H
/* The records of journal.h. */
#include <stddef.h>
#include "felt.h"

typedef struct { Felt address; Felt key; Felt value; } Slot;
/* used: the value is known. mark belongs to the owner of the table and no
 * undo changes it. */
typedef struct { Slot slot; int used; int mark; } Bucket;
/* What a write found in its bucket. */
typedef struct { size_t index; Felt value; int used; } Undo;
/* Where the three logs stood when a call began. */
typedef struct { size_t written; size_t emitted; size_t sent; } Mark;
#endif
