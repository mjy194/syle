#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include "../backend_ops.hpp"
#include "../stage2_mmu.hpp"
#include "ept.hpp"

namespace syle {

    /* Static Intel VT-x backend descriptor (constinit, zero heap/RTTI). */
    [[nodiscard]] const hv_backend_ops &vmx_backend_ops() noexcept;

    /* Wrap an existing Intel EPT instance in the vendor-neutral stage2_mmu view. */
    [[nodiscard]] stage2_mmu make_ept_stage2_mmu(ept &tables) noexcept;

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
