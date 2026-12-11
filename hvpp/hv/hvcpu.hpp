#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "abi/arch_state.h"
#include "abi/cpu_exit.h"
#include "abi/nested_ops.h"
#include "hv_types.hpp"
#include "hvmem.hpp"

struct lvn_context;
struct fbd_bank;

struct hv_msr_lists;

namespace syle {

    class hv;

    /* Fixed-size heapless storage capacity for placement-constructed hvcpu_impl<Backend>. */
    inline constexpr size_t kHvCpuSlotBytes = 2048;

    // Unified hardware vCPU execution interface.
    // Concrete backend implementations inherit via detail::hvcpu_impl<Backend> and
    // are instantiated in-place inside hvcpu_slot by hv::make_cpu / hv::make_cpu_as.
    // Non-virtual destructor + virtual destroy() avoids operator delete and
    // __cxa_pure_virtual references in freestanding -nostdlib builds.
    class hvcpu {
        public:
            using executor = lvs_result (*)(void *, lvs_state *, const lvs_ops *);

            explicit hvcpu(lvs_state *data) noexcept : _data(data) {}
            ~hvcpu() noexcept = default;

            hvcpu(const hvcpu &) = delete;
            hvcpu &operator=(const hvcpu &) = delete;
            hvcpu(hvcpu &&) = delete;
            hvcpu &operator=(hvcpu &&) = delete;

            // Unified backend-neutral vCPU interface (implemented by hvcpu_impl<Backend>).
            [[nodiscard]] virtual hv_status bind_pcpu(uint32_t) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status unbind_pcpu() noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status get_regs(hv_gprs &) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_regs(const hv_gprs &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status get_sregs(hv_sregs &) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_sregs(const hv_sregs &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status get_msr(uint32_t, uint64_t &) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_msr(uint32_t, uint64_t) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_controls(const hv_cpu_controls &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status inject_event(const hv_event &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status request_irq_window(bool) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status run(hv_exit &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual uint32_t vcpu_id() const noexcept {
                return 0;
            }
            [[nodiscard]] virtual int32_t bound_pcpu() const noexcept {
                return -1;
            }
            [[nodiscard]] virtual hv_vendor backend_vendor() const noexcept {
                return hv_vendor::unknown;
            }
            [[nodiscard]] virtual bool quarantined() const noexcept {
                return false;
            }

            // Legacy C-bank execution interface (preserved during vm/vcpu migration).
            bool attach_legacy_bank(lvs_state *data) noexcept {
                if (!data)
                    return false;
                if (_data)
                    return _data == data;
                _data = data;
                return true;
            }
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
            [[nodiscard]] bool nested_enabled() const noexcept {
                return _nested_bound;
            }
            [[nodiscard]] syle_nested_status handle_virt_exit(uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                              uint32_t insn_len, uint64_t qualification,
                                                              uint64_t rflags) noexcept;
            [[nodiscard]] syle_nested_status handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                             uint64_t &value) noexcept;
            [[nodiscard]] bool quiesce_nested() noexcept;
            [[nodiscard]] bool release_nested() noexcept;

        protected:
            friend class hvcpu_slot;
            [[nodiscard]] virtual hv_status destroy() noexcept {
                return hv_status::ok;
            }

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

    /* Heapless value-owning handle for an in-place hvcpu_impl<Backend> (no raw hvcpu* in callers).
     * Active vCPUs must be drained via destroy() before destruction (fail-stop on leak). */
    class hvcpu_slot final {
        public:
            constexpr hvcpu_slot() noexcept = default;
            ~hvcpu_slot() noexcept {
                if (_occupied)
                    __builtin_trap();
            }
            hvcpu_slot(const hvcpu_slot &) = delete;
            hvcpu_slot &operator=(const hvcpu_slot &) = delete;
            hvcpu_slot(hvcpu_slot &&) = delete;
            hvcpu_slot &operator=(hvcpu_slot &&) = delete;

            [[nodiscard]] bool active() const noexcept {
                return _occupied;
            }

            [[nodiscard]] explicit operator bool() const noexcept {
                return _occupied;
            }

            [[nodiscard]] hvcpu &cpu() noexcept {
                if (!_occupied)
                    __builtin_trap();
                return *__builtin_launder(reinterpret_cast<hvcpu *>(_storage));
            }

            [[nodiscard]] const hvcpu &cpu() const noexcept {
                if (!_occupied)
                    __builtin_trap();
                return *__builtin_launder(reinterpret_cast<const hvcpu *>(_storage));
            }

            [[nodiscard]] hvcpu *operator->() noexcept {
                return &cpu();
            }

            [[nodiscard]] const hvcpu *operator->() const noexcept {
                return &cpu();
            }

            [[nodiscard]] hvcpu &operator*() noexcept {
                return cpu();
            }

            [[nodiscard]] const hvcpu &operator*() const noexcept {
                return cpu();
            }

            [[nodiscard]] hv_status destroy(hvmem &mem) noexcept {
                if (!_occupied)
                    return hv_status::ok;
                if (_mem_id != reinterpret_cast<uintptr_t>(&mem))
                    return hv_status::invalid_arg;
                const auto st = cpu().destroy();
                if (st != hv_status::ok)
                    return st;
                _occupied = false;
                _mem_id = 0;
                mem.release_vcpu();
                return hv_status::ok;
            }

        private:
            friend class hv;
            alignas(64) uint8_t _storage[kHvCpuSlotBytes]{};
            uintptr_t _mem_id{};
            bool _occupied{};
    };

}  // namespace syle
#endif
