#ifndef SYLE_LINUX_VCPU_STATE_H
#define SYLE_LINUX_VCPU_STATE_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
#define SYLE_LVS_ALIGNAS(n) alignas(n)
extern "C" {
#else
#define SYLE_LVS_ALIGNAS(n) _Alignas(n)
#endif
#define LVS_MSR_COUNT 6u
extern const uint32_t lvs_msr_ids[LVS_MSR_COUNT];
struct lvs_ops {
 void *ctx;
 bool (*save_fx)(void *,uint8_t *);
 bool (*load_fx)(void *,const uint8_t *);
 bool (*read_msr)(void *,uint32_t,uint64_t *);
 bool (*write_msr)(void *,uint32_t,uint64_t);
 bool (*enter)(void *);
};
struct lvs_image {
#ifdef SYLE_M2_WINDOWS
 SYLE_LVS_ALIGNAS(64) uint8_t fx[576]; /* Standard XSAVE legacy area and header. */
#else
 SYLE_LVS_ALIGNAS(16) uint8_t fx[512];
#endif
 uint64_t msr[LVS_MSR_COUNT];
};
struct lvs_state {
 struct lvs_image host,guest;
 struct lvs_ops owner;
 bool ready,host_dirty,guest_valid;
 void *execution; /* Stable C++ vCPU binding; clear only after execution drains. */
};
enum lvs_result { LVS_BAD_STATE,LVS_CAPTURE_FAILED,LVS_ENTRY_FAILED,
 LVS_GUEST_CAPTURE_FAILED,LVS_HOST_DIRTY,LVS_EXIT };
/* Fresh zeroed, 16-byte aligned object. No privilege or hardware operations.
 * Caller pins one CPU, disables IRQs, prevents concurrent/reentrant access,
 * and compiles all reachable code general-registers-only/no-red-zone.
 * Callbacks may partially mutate before reporting failure. save/read must
 * not mutate the architectural state they capture. enter returns true only
 * after a VM exit; false guarantees no guest instruction executed. All buffers
 * stay resident. This layer cannot validate privileged backend behavior.
 * VMCS owns EFER/PAT, FS/GS bases, SYSENTER and DEBUGCTL separately.
 * The Windows XSAVE profile uses the standard header and x87/SSE only.
 */
bool lvs_init(struct lvs_state *);
/* HOST_DIRTY requires retry with identical backend or fatal stop; no ordinary
 * host continuation or guest reentry. A failed guest capture invalidates guest.
 * ENTRY_FAILED never implies successful guest execution. */
enum lvs_result lvs_run(struct lvs_state *,const struct lvs_ops *);
bool lvs_restore_host(struct lvs_state *,const struct lvs_ops *);
#ifdef __cplusplus
}
#endif
#undef SYLE_LVS_ALIGNAS
#endif
