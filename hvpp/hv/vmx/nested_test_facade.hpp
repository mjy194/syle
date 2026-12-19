#pragma once

#include "vmx_backend.hpp"

namespace syle::vmx {

    // Host test-only inspection & direct VMCS12 driving facade.
    // Production kernel code uses only vmx::backend's narrow nested_handle API.
    struct nested_test_facade {
            using handle = backend::nested_handle;
            using op = backend::nested_op;
            using status = backend::nested_exec_status;

            static bool init(handle h, uint64_t on_region, uint64_t vmcs_region, uint32_t phys_bits) noexcept {
                return h._owner ? h._owner->_nested.vmcs_init(on_region, vmcs_region, phys_bits) : false;
            }
            static bool has_root(handle h) noexcept {
                return h._owner ? h._owner->_nested.vmcs_has_root() : false;
            }
            static bool running(handle h) noexcept {
                return h._owner ? h._owner->_nested.vmcs_running() : false;
            }
            static bool entry_commit(handle h) noexcept {
                return h._owner ? h._owner->_nested.vmcs_entry_commit() : false;
            }
            static bool peek(handle h, uint32_t field, uint64_t &val) noexcept {
                return h._owner ? h._owner->_nested.vmcs_peek(field, val) : false;
            }
            static status execute(handle h, op cmd, uint64_t operand, uint64_t field, uint64_t value, uint64_t flags,
                                  uint64_t &out_value, uint64_t &out_flags) noexcept {
                return h._owner ? h._owner->_nested.vmcs_execute(cmd, operand, field, value, flags, out_value, out_flags)
                                : status::unsupported;
            }

            // Callback adapters reusing vcpu's single canonical VMCS12 callbacks.
            static constexpr auto peek_cb = &vcpu::vmcs12_peek_cb;
            static constexpr auto exit_store_cb = &vcpu::vmcs12_exit_store_cb;
            static constexpr auto current_gpa_cb = &vcpu::vmcs12_current_gpa_cb;
            static constexpr auto return_from_l2_cb = &vcpu::vmcs12_return_from_l2_cb;

            // Synthetic test binding for pre-allocated test-owned VMCS fixtures.
            static void bind_synthetic_vmcs(vcpu &cpu, int32_t pcpu_id, uint64_t vmcs_pa, uint64_t eptp,
                                            uint64_t cr0) noexcept {
                cpu.pcpu_id = pcpu_id;
                cpu.vmcs_pa = vmcs_pa;
                cpu.eptp = eptp;
                cpu.sregs.cr0 = cr0;
            }
            static void unbind_synthetic_vmcs(vcpu &cpu) noexcept {
                cpu.pcpu_id = -1;
                cpu.vmcs_pa = 0u;
            }
            static const hv_gprs &gprs(const vcpu &cpu) noexcept {
                return cpu.gprs;
            }
    };

}  // namespace syle::vmx
