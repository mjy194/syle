#ifndef SYLE_VM_HV_ACCESS_H
#define SYLE_VM_HV_ACCESS_H

#include <stdbool.h>
#include <stdint.h>

#include "../hv/host/host_lane.h"
#include "../hv/host/host_pool.h"
#include "../support/diag_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

bool syle_vm_host_safe(void);
void syle_vm_host_fatal(void);
struct firmware_vm;
struct cpu_control_state;
bool syle_vm_clock_sync(void);
bool syle_vm_clock_sync_vm(struct firmware_vm *);
bool syle_vm_irq_identity(void);
bool syle_vm_sync_paging(struct cpu_control_state *);
bool syle_vm_poll_lapic(unsigned);
bool syle_vm_lapic_before(unsigned, unsigned *);
bool syle_vm_lapic_accepted(unsigned, unsigned);
bool syle_vm_invlpg(const uint64_t *, uint64_t, uint64_t, unsigned, bool);

#ifdef __cplusplus
}

namespace syle::vm {

inline bool vmcs_read(uint32_t field, uint64_t *value) {
    return syle_hv_read_lane(syle_hv_selected_lane(), field, value);
}

inline bool vmcs_read_traced(uint32_t field, uint64_t *value) {
    if (vmcs_read(field, value))
        return true;
    syle_diag_finish();
    syle_diag_text("OVMF.CLOCK_APIC vmread_failed field=");
    syle_diag_hex(field);
    syle_diag_text("\n");
    return false;
}

inline bool vmcs_write(uint32_t field, uint64_t value) {
    return syle_hv_write_lane(syle_hv_selected_lane(), field, value);
}

inline bool vmcs_irq_write(void *ctx, uint32_t field, uint64_t value) {
    (void)ctx;
    uint64_t readback = 0;
    return vmcs_write(field, value) && vmcs_read(field, &readback) && readback == value;
}

inline bool vmcs_pic_write(void *ctx, uint32_t field, uint64_t value) {
    (void)ctx;
    return vmcs_write(field, value);
}

}  // namespace syle::vm
#endif

#endif
