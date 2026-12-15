#ifndef SYLE_VM_VMEM_GUEST_ACCESS_HPP
#define SYLE_VM_VMEM_GUEST_ACCESS_HPP

#include <cstddef>
#include <cstdint>

#include "../vcpu/vcpu.hpp"
#include "vmem.hpp"

namespace syle {

    using phys_to_virt_fn = void *(*)(uint64_t hpa) noexcept;

    [[nodiscard]] bool guest_gpa_rw(vmem *mem, phys_to_virt_fn p2v, uint64_t gpa, void *buf, size_t len,
                                    bool write) noexcept;
    [[nodiscard]] bool guest_gpa_validate(vmem *mem, phys_to_virt_fn p2v, uint64_t gpa, size_t len,
                                          bool write) noexcept;
    [[nodiscard]] bool guest_gva_to_gpa(vmem *mem, phys_to_virt_fn p2v, uint64_t cr0, uint64_t cr3, uint64_t gva,
                                        uint64_t &out_gpa) noexcept;
    [[nodiscard]] bool guest_gva_validate(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, size_t len, bool write,
                                          const hv_sregs &sregs) noexcept;
    [[nodiscard]] bool guest_gva_rw(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, void *buf, size_t len, bool write,
                                    const hv_sregs &sregs) noexcept;
    [[nodiscard]] bool guest_gva_prepare_write(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, size_t len,
                                               const hv_sregs &sregs, vcpu::write_span &out) noexcept;

}  // namespace syle

#endif /* SYLE_VM_VMEM_GUEST_ACCESS_HPP */
