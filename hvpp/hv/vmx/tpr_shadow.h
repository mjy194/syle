#ifndef SYLE_VCPU_TPR_SHADOW_H
#define SYLE_VCPU_TPR_SHADOW_H
#include <stdbool.h>
#include <stdint.h>

/* Per-vCPU VMX virtual-APIC resource. Retain the page even if mapping or VMCS
 * programming fails; release only after its VMCS is detached. value points
 * at the TPR byte, not the page base. Failed free retains the entire record. */
struct vcpu_tpr_shadow {
        uint64_t page;
        volatile uint8_t *value;
        uint8_t threshold;
};

/* Caller proves VMCS detachment. Successful free revokes all borrowed views. */
static inline bool vcpu_tpr_release(struct vcpu_tpr_shadow *tpr, int (*free_page)(uint64_t)) {
    if (tpr->page && !free_page(tpr->page))
        return false;
    struct vcpu_tpr_shadow zero = {0, 0, 0};
    *tpr = zero;
    return true;
}
#endif
