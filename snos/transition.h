#ifndef SNOS_TRANSITION_H
#define SNOS_TRANSITION_H
#include "snos.h"

/* Private conversion. Only a class-authenticating consumer may opt into
 * deployments. The Patricia updater checks the previous values, key
 * shapes, non-membership and duplicate rows. */
SnosChange *snos_changes(const SnosCapture *capture, int deployments);
/* Private. Only pass the original input and an authenticated capture
 * produced from it. The provider and both callbacks have been checked. */
const char *snos_run_prepared(const SnosInput *s, const SnosPrepared *job,
                              const SnosProvider *provider, SnosRun **out, SnosReport *report);
#endif
