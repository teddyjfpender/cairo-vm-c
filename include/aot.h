#ifndef CVM_AOT_H
#define CVM_AOT_H
#include "cvm.h"

/* Only link trusted code built by this version of tools/emit.c. Binding
 * checks every program word before using any specialization. Native
 * code must outlive its binding, including across cvm_reset. NULL detaches.
 * Hints, stop conditions, step accounting and trace writes stay in the VM. */
typedef struct CvmModule CvmModule;
CvmError cvm_attach(Cvm *v, const CvmModule *module);
#endif
