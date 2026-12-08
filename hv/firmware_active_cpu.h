#ifndef SYLE_FIRMWARE_ACTIVE_CPU_H
#define SYLE_FIRMWARE_ACTIVE_CPU_H
#include "firmware_cpu_profile.h"
#ifdef __cplusplus
extern "C" {
#endif
bool fca_supported(const struct fcp_host*);
bool fca_query(const struct fcp_host*,uint32_t,uint32_t,struct fcp_result*);
#ifdef __cplusplus
}
#endif
#endif
