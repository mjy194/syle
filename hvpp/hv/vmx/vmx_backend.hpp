#ifndef SYLE_HV_VMX_BACKEND_HPP
#define SYLE_HV_VMX_BACKEND_HPP

#include "../backend_ops.hpp"
#include "../hv.hpp"
#include "ept.hpp"

namespace syle {

    /* Static Intel VT-x backend descriptor (constinit, zero heap/RTTI). */
    [[nodiscard]] const hv_backend_ops &vmx_backend_ops() noexcept;

    /* Wrap an existing Intel EPT instance in the vendor-neutral hv::mmu view. */
    [[nodiscard]] hv::mmu make_ept_mmu(ept &tables) noexcept;

}  // namespace syle
#endif /* SYLE_HV_VMX_BACKEND_HPP */
