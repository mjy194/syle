#ifndef SYLE_VM_BSP_RUNTIME_HPP
#define SYLE_VM_BSP_RUNTIME_HPP

#include "run.h"

#ifdef __cplusplus
extern "C" {
#endif

struct firmware_vm;
struct firmware_vcpu_execution;
struct firmware_smp_state;

enum syle_bsp_schedule {
    SYLE_BSP_SOLO,
    SYLE_BSP_FIXED_GROUP,
    SYLE_BSP_RUNTIME_GROUP
};

/* Borrowed for one synchronous entry transaction; owners must remain pinned. */
struct syle_bsp_entry {
    struct syle_vm_handle handle;
    struct firmware_vm *platform;
    struct firmware_vcpu_execution *cpu;
    struct firmware_smp_state *smp;
    uint64_t vmcs, remaining, *consumed, *observed, *diagnostic_reason;
    uint64_t irq_attempt, window_attempt, halt_entry_event;
    __uint128_t peer_mask;
    unsigned lapic_vector;
    enum syle_bsp_schedule schedule;
    bool parallel_l1, schedule_peers, force_serial, classify_nested_register;
    const bool *native_irq;
    bool disk, native_paging, smp_enabled, halt_enabled, observe_halt, debug_pf;
    bool pic_connected, staged, windowed, halt_receipt, entered_halted;
};

struct syle_bsp_prepare_caps {
    uint64_t vmcs;
    uint64_t *reason;
    uint64_t primary; // Low required-1 and high allowed-1 bits of the VMX capability MSR.
    unsigned timer_shift, cpu_count;
    enum syle_bsp_schedule schedule;
    bool disk, halt, observe_halt, console, smp, runtime_smp;
    bool native_profile, park_for_peers, force_serial, nested_register, debug_pf;
};

enum vm_round_outcome syle_round_enter_native(struct firmware_vm *, uint64_t, uint64_t *);
bool syle_bsp_execute_entry(const struct syle_bsp_entry *);

#ifdef __cplusplus
}
#endif

#endif
