#ifndef SYLE_HV_VMX_NATIVE_HPP
#define SYLE_HV_VMX_NATIVE_HPP

#include <cstdint>

#include "hw/host.h"
#include "vmx_backend.hpp"

namespace syle::vmx {

    /* ABI-matched native VM-entry/exit save area shared with vmx_entry.S. */
    struct native_entry_ctx {
            uint64_t gpr[15]{}; /* AX, BX, CX, DX, SI, DI, BP, R8..R15 */
            uint64_t cr2{};
            uint64_t host_cr2{};
            uint32_t resume{};
            uint32_t status{};
            uint8_t host_gdtr[10]{};
            uint8_t host_idtr[10]{};
    };

    /* Production native Intel VMX pCPU controller owning one lvh_context and
     * wiring real x86-64 VMX instructions into vmx::backend::open_pcpu/close_pcpu. */
    class native_pcpu final {
        public:
            constexpr native_pcpu() noexcept = default;
            native_pcpu(const native_pcpu &) = delete;
            native_pcpu &operator=(const native_pcpu &) = delete;

            [[nodiscard]] hv_status open(uint32_t pcpu_id, const sg_memory_ops &mem_ops) noexcept;
            [[nodiscard]] hv_status close() noexcept;
            [[nodiscard]] bool invept(uint64_t eptp) const noexcept;

            [[nodiscard]] bool active() const noexcept { return _opened && _session.cpu.active; }
            [[nodiscard]] uint32_t pcpu_id() const noexcept { return _pcpu_id; }
            [[nodiscard]] native_entry_ctx &entry_ctx() noexcept { return _entry; }
            [[nodiscard]] const native_entry_ctx &entry_ctx() const noexcept { return _entry; }
            [[nodiscard]] lvh_context &session() noexcept { return _session; }

        private:
            lvh_context _session{};
            lvh_ops _ops{};
            native_entry_ctx _entry{};
            uint64_t _current_vmcs{};
            uint32_t _pcpu_id{};
            bool _opened{};
            bool _vmxe_enabled_by_us{};
    };

    /* Resident native pCPU controllers (constinit, zero .init_array). */
    [[nodiscard]] native_pcpu &bsp_native_pcpu() noexcept;
    [[nodiscard]] native_pcpu *native_pcpu_at(uint32_t pcpu_id) noexcept;

}  // namespace syle::vmx

#endif /* SYLE_HV_VMX_NATIVE_HPP */
