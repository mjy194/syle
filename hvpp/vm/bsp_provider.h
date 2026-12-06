#pragma once

#include "bsp_exits.h"
#include "firmware_observe.h"

/* Private assembly boundary for the scoped native provider. This record
 * contains no operations: native instructions call the named services. */
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vm;
struct syle_bsp_native_state {
    uint64_t domain, ept_caps;
    uint32_t clock_cpu;
    unsigned cpu_count;
    const struct win_cpu_identity *identity;
    bool pause, halt, disk, nested, scaled_tsc, inject_gp, trace_cpuid, observe_halt;
};

struct syle_bsp_native_state syle_bsp_get_native_state(const struct firmware_vm *);
struct syle_halt_io syle_bsp_native_halt_io(void);
bool syle_bsp_native_read(uint32_t, uint64_t *);
bool syle_bsp_native_write(uint32_t, uint64_t);
bool syle_bsp_native_irq_write(void *, uint32_t, uint64_t);
size_t syle_bsp_native_fetch(uint64_t, uint8_t *);
bool syle_bsp_native_cpuid(uint32_t, uint32_t, struct fcp_result *);
bool syle_bsp_native_trace_cpuid(uint32_t, uint32_t, struct fcp_result *);
bool syle_bsp_native_clock_sync(void);
bool syle_bsp_native_irq_identity(void);
bool syle_bsp_native_quiescent(void);
bool syle_bsp_native_tsc_ready(void);
bool syle_bsp_native_debug_gate(struct fcmd_gate *);
bool syle_bsp_native_invlpg(const uint64_t *, uint64_t, uint64_t, unsigned, bool);
bool syle_bsp_native_commit_failed(void);
bool syle_bsp_native_pause_read(uint32_t, uint64_t *);
void syle_bsp_native_trace_text(const char *);
void syle_bsp_native_trace_hex(uint64_t);
void syle_bsp_native_observe_halt(uint64_t, uint64_t);
bool syle_bsp_native_instructions(struct firmware_vm *, const struct firmware_exit_frame *);
bool syle_bsp_native_tsc(struct firmware_vm *, uint64_t, const struct firmware_exit_frame *);
#ifdef __cplusplus
}
#endif
