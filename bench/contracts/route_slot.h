#ifndef CVM_ROUTE_SLOT_H
#define CVM_ROUTE_SLOT_H
#include "felt.h"

/* Shared public storage record. The field names and LP64 layout are ABI-stable. */
typedef struct { Felt address; Felt key; Felt value; } RouteSlot;
#endif
