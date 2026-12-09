#include "../../../hv/abi/hw_field.h"
#include "pmu.h"

bool gpm_rdpmc(const struct guest_pmu *p, bool available, uint32_t index, unsigned cpl, uint64_t cr4, uint64_t *value) {
    if (!available || index >= GPM_COUNTERS || (cpl && !(cr4 & (1u << 8))))
        return false;
    *value = p->counter[index];
    return true;
}

enum gpm_instruction_result gpm_retire_rdpmc(const struct guest_pmu *pmu, bool available, uint64_t gpr[15],
                                             unsigned cpl, uint64_t cr4, uint64_t rip, uint64_t length, uint64_t flags,
                                             bool clear_rf, void *context, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!pmu || !gpr || !write || length != 2)
        return GPM_INSTRUCTION_REJECTED;
    uint64_t count;
    if (!gpm_rdpmc(pmu, available, (uint32_t)gpr[2], cpl, cr4, &count))
        return GPM_INSTRUCTION_GP;
    gpr[0] = (uint32_t)count;
    gpr[3] = count >> 32;
    if (clear_rf && (flags & 0x10000) && !write(context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), flags & ~UINT64_C(0x10000)))
        return GPM_INSTRUCTION_REJECTED;
    return write(context, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + length) ? GPM_INSTRUCTION_COMMITTED : GPM_INSTRUCTION_REJECTED;
}

enum gpm_result gpm_msr(struct guest_pmu *p, uint32_t msr, bool write, uint64_t *v) {
    if (msr >= 0xc1 && msr < 0xc1 + GPM_COUNTERS) {
        unsigned i = msr - 0xc1;
        if (write)
            p->counter[i] = (uint64_t)(int64_t)(int32_t)*v & GPM_MASK;
        else
            *v = p->counter[i];
    } else if (msr >= 0x186 && msr < 0x186 + GPM_COUNTERS) {
        unsigned i = msr - 0x186;
        if (write) {
            /* No pin control or cross-thread counting. */
            if (*v & ~UINT64_C(0xffd7ffff))
                return GPM_GP;
            p->select[i] = (uint32_t)*v;
        } else
            *v = p->select[i];
    } else if (msr == 0x38f) {
        if (write) {
            if (!gpm_valid_global(*v))
                return GPM_GP;
            p->global = (uint32_t)*v;
        } else
            *v = p->global;
    } else if (msr == 0x38e) {
        if (write)
            return GPM_GP;
        *v = p->status;
    } else if (msr == 0x390) {
        if (write) {
            if (!gpm_valid_global(*v))
                return GPM_GP;
            p->status &= ~(uint32_t)*v;
        } else
            *v = 0;
    } else
        return GPM_UNKNOWN;
    return GPM_OK;
}

enum gpm_result gpm_guest_msr(struct guest_pmu *p, bool counting, uint32_t msr, bool write, uint64_t *value) {
    if (!counting && msr != 0x38f)
        return GPM_UNKNOWN;
    return gpm_msr(p, msr, write, value);
}
