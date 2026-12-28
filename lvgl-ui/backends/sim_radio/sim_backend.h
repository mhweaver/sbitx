#ifndef UNIFIED_SIM_BACKEND_H
#define UNIFIED_SIM_BACKEND_H

#include "rig_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

rig_backend_t *sim_backend_create(rig_profile_t profile);

#ifdef __cplusplus
}
#endif

#endif /* UNIFIED_SIM_BACKEND_H */
