#ifndef SYLE_VM_VMEM_AD_HPP
#define SYLE_VM_VMEM_AD_HPP

#include <cstdint>

namespace syle {

    /* Atomic guest PTE accessed (0x20) / dirty (0x40) bit transition helper. */
    template <uint64_t BitMask>
    [[nodiscard]] inline bool vmem_cas_pte_bit(uint64_t *entry, uint64_t expected, uint64_t desired) noexcept {
        if (!entry || (reinterpret_cast<uintptr_t>(entry) & 7u) || (expected & BitMask) ||
            desired != (expected | BitMask))
            return false;
        return __atomic_compare_exchange_n(entry, &expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }

}  // namespace syle
#endif /* SYLE_VM_VMEM_AD_HPP */
