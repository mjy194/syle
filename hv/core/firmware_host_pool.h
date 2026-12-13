#ifndef SYLE_FIRMWARE_HOST_POOL_H
#define SYLE_FIRMWARE_HOST_POOL_H
#include "firmware_cpu.h"
#include "../../hvpp/hv/host/host_pool_resources.h"
#include "../../hvpp/hv/host/reference_clock.h"
#ifdef SYLE_HOST_PARALLEL
#include "../../hvpp/hv/abi/arch_state.h"
#include "../../include/syle/host_ap.h"
/* Mailbox addresses must remain stable while
 * kernel AP entry callbacks or remote requests retain pointers into the pool. */
enum fmp_operation { FMP_ACQUIRE, FMP_OPEN, FMP_CLOSE, FMP_READ, FMP_WRITE, FMP_SWITCH,
                     FMP_CLEAR, FMP_INVEPT, FMP_SHOOTDOWN, FMP_RESET, FMP_TSC,
                     FMP_BIND_VCPU,
#ifdef SYLE_NESTED_VMX
                     FMP_READ_BATCH, FMP_WRITE_BATCH,
#endif
                     FMP_RELEASE_VMCS, FMP_CALLBACK, FMP_RUN
};
struct fmp_cpu {
#ifdef __cplusplus
 alignas(64) uint64_t request,done;
#else
 _Alignas(64) uint64_t request,done;
#endif
 unsigned id,ap_id,host_ipis,previous_ipis;
 struct host_ap *cpu;
 struct firmware_cpu_session session;
 uint64_t a,b,value,run_reason,tsc_uncertainty;
 enum fmp_operation op;
 enum lvs_result run;
 bool ok,waking;
 bool (*cb_fn)(void *);
 void *cb_ctx;
 uint64_t cb_token,cb_retired_token;
 uint64_t entries,l1_pairs,nested_pairs,overlap_ticks,shootdowns,nested_flushes;
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_HOST_PARALLEL)
#ifdef SYLE_NESTED_VMX
 bool register_burst_ok;
#endif
 unsigned entry_write_count;
 struct {uint32_t field;uint64_t value;} entry_writes[6];
#endif
};
#endif
/* Physical topology, AP execution lanes and cross-CPU coordination. This is
 * instance lifetime storage; never clear it as part of fresh Guest state.
 * Guest vCPU registers, VMCS pages and device state remain VM-owned. */
struct firmware_host_pool {
#ifdef SYLE_FAST_REFERENCE
 struct firmware_reference_clock reference_clock;
#endif
 struct firmware_cpu_session bsp;
 struct syle_host_pool_state resources;
#ifdef SYLE_HOST_PARALLEL
 struct fmp_cpu aps[HOST_AP_LIMIT];
 struct host_apic apic;
 unsigned count,bsp_id,selected;
 uint64_t cross_ipis,bsp_flushes,all_l1_overlaps,all_nested_overlaps;
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_HOST_PARALLEL)
 bool stage_entry;
#endif
#endif
};
/* Include the mode bits even when two modes happen to use the same size. */
enum {
 SYLE_HOST_POOL_LAYOUT = 0
#ifdef SYLE_FAST_REFERENCE
 | 1u
#endif
#ifdef SYLE_HOST_PARALLEL
 | 2u
#ifdef SYLE_RUNTIME_SMP
 | 4u
#endif
#ifdef SYLE_NESTED_VMX
 | 8u
#endif
#endif
};
#endif
