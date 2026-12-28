#ifndef SNOS_TRANSITION_H
#define SNOS_TRANSITION_H
#include "snos.h"

/* Private conversion. Only a class-authenticating consumer may opt into
 * deployments. The Patricia updater checks the previous values, key
 * shapes, non-membership and duplicate rows. */
SnosChange *snos_changes(const SnosCapture *capture, int deployments);
#endif
