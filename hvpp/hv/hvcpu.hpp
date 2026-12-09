#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "abi/arch_state.h"
#include "abi/cpu_exit.h"
#include "abi/nested_ops.h"

struct lvn_context;
struct fbd_bank;

struct hv_msr_lists;

namespace syle {

    // Migration boundary over the existing, address-stable execution bank. The VM
    // owns the bank; VMCS/native assembly continue to reference that exact storage.
    // A VM-owned vcpu retains this object; hardware and AP mailboxes still borrow
    // the original bank, never a temporary C++ access object.
    // A caller pins the physical CPU and excludes reentry for the entire operation.
    class hvcpu final {
        public:
            using executor = lvs_result (*)(void *, lvs_state *, const lvs_ops *);

            explicit hvcpu(lvs_state *data) noexcept : _data(data) {}

            hvcpu(const hvcpu &) = delete;
            hvcpu &operator=(const hvcpu &) = delete;
            hvcpu(hvcpu &&) = delete;
            hvcpu &operator=(hvcpu &&) = delete;

            bool bind_native(lvn_context *, fbd_bank *) noexcept;
            bool bind_architecture(const cpu_arch_backend &) noexcept;
            uint64_t state_identity() const noexcept;
            bool read_register(cpu_register, uint64_t &) const noexcept;
            bool write_register(cpu_register, uint64_t) noexcept;
            bool write_controls(const cpu_control_state &) noexcept;
            // Exclusive execution owner only; read after host state restoration.
            void invalidate_exit() noexcept;
            bool read_exit(cpu_exit_snapshot &) const noexcept;
            bool read_extended(lvs_image &) const noexcept;
            bool write_extended(const lvs_image &) noexcept;

            [[nodiscard]] bool init() noexcept;
            [[nodiscard]] lvs_result run(const lvs_ops *) noexcept;

            [[nodiscard]] lvs_result run_with(const lvs_ops *ops, executor execute, void *context) noexcept {
                return execute ? execute(context, _data, ops) : run(ops);
            }

            // Hardware VM-entry/exit lists switch the same authoritative MSR bank.
            // The caller pins the owner and supplies a nonzero host-stable slice id.
            [[nodiscard]] lvs_result run_list(const lvs_ops *, struct hv_msr_lists &, uint64_t &cached_slice,
                                              uint64_t slice) noexcept;
            [[nodiscard]] bool restore_host(const lvs_ops *) noexcept;

            /* Optional hardware-backend nested virtualization attachment (opaque to VM). */
            [[nodiscard]] bool bind_nested(const syle_nested_ops &ops) noexcept;
            [[nodiscard]] bool nested_enabled() const noexcept { return _nested_bound; }
            [[nodiscard]] syle_nested_status handle_virt_exit(uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                              uint32_t insn_len, uint64_t qualification,
                                                              uint64_t rflags) noexcept;
            [[nodiscard]] syle_nested_status handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                             uint64_t &value) noexcept;
            [[nodiscard]] bool quiesce_nested() noexcept;
            [[nodiscard]] bool release_nested() noexcept;

        private:
            class host_scope;
            [[nodiscard]] bool aligned() const noexcept;
            [[nodiscard]] lvs_result enter(const lvs_ops &) noexcept;
            lvs_state *_data;
            lvn_context *_native{};
            fbd_bank *_debug{};
            cpu_arch_backend _architecture{};
            syle_nested_ops _nested{};
            bool _nested_bound{};
    };

}  // namespace syle
#endif
