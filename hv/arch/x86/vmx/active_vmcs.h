#ifndef SYLE_VMX_ACTIVE_VMCS_H
#define SYLE_VMX_ACTIVE_VMCS_H
#include <stdbool.h>
#include <stdint.h>
/* Software admission bound per pinned host CPU, independent of Guest identity.
 * Exhaustion rejects a new VMPTRLD before touching hardware. This set records
 * successful loads, including noncurrent VMCSs; it does not prove allocation
 * ownership or permit the same page to be used on a second CPU. Callers retain
 * their exclusive-page and CPU-pinning contracts. No concurrent/reentrant use. */
#define VMX_ACTIVE_VMCS_LIMIT 128u
struct vmx_active_vmcs {
    uint64_t pages[VMX_ACTIVE_VMCS_LIMIT];
};
/* Reserve a slot without mutating state. Commit only after successful VMPTRLD.
 * The slot remains valid because the pinned caller excludes concurrent entry. */
static inline uint64_t *vmx_active_vmcs_slot(struct vmx_active_vmcs *set,
                                           uint64_t page) {
    if (!set || !page || (page & 4095)) return 0;
    uint64_t *empty = 0;
    for (unsigned i = 0; i < VMX_ACTIVE_VMCS_LIMIT; i++) {
        if (set->pages[i] == page) return &set->pages[i];
        if (!set->pages[i] && !empty) empty = &set->pages[i];
    }
    return empty;
}
/* Call only after VMCLEAR has succeeded; clearing a never-loaded page is valid. */
static inline void vmx_active_vmcs_clear(struct vmx_active_vmcs *set,
                                         uint64_t page) {
    for (unsigned i = 0; i < VMX_ACTIVE_VMCS_LIMIT; i++)
        if (set->pages[i] == page) set->pages[i] = 0;
}
static inline bool vmx_active_vmcs_empty(const struct vmx_active_vmcs *set) {
    for (unsigned i = 0; i < VMX_ACTIVE_VMCS_LIMIT; i++)
        if (set->pages[i]) return false;
    return true;
}
#endif
