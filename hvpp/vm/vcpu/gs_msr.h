#ifndef SYLE_HVPP_GS_COMMIT_H
#define SYLE_HVPP_GS_COMMIT_H
#ifdef __cplusplus
extern "C" {
#endif
#include "gs_msr_stage.h"
/* Failure may have changed VMCS; caller must stop and never resume. */
bool lgsc_apply(uint64_t gpr[15],uint64_t rip,uint64_t gs,unsigned cpl,
 uint64_t reason,unsigned length,void *ctx,
 bool (*write)(void*,uint32_t,uint64_t));
#ifdef __cplusplus
}
#endif
#endif
