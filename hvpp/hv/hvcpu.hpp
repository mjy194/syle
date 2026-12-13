#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "abi/arch_state.h"
#include "abi/cpu_exit.h"
#include "hv_types.hpp"
#include "hvmem.hpp"

struct lvn_context;
struct fbd_bank;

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
            [[nodiscard]] virtual hv_status get_xstate(hv_xstate &) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_xstate(const hv_xstate &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_msr_swap_list(const hv_msr_swap_entry *, size_t,
                                                              const hv_msr_swap_entry *, size_t) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status run(hv_exit &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status run_with_enter(hv_exit &out, bool (*enter_override)(void *)) noexcept {
                (void)enter_override;
                return run(out);
            }
            [[nodiscard]] virtual uint32_t vcpu_id() const noexcept {
                return 0;
            }
            /* Pin/unpin the vCPU to its currently bound pCPU (blocks cross-pCPU bind_pcpu and
             * unbind_pcpu with hv_status::busy while still allowing destroy() teardown).
             * Callers must revoke fixed-owner scheduling and drain execution before unpinning. */
            [[nodiscard]] virtual hv_status pin_pcpu(bool) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual bool pcpu_pinned() const noexcept {
                return false;
            }
            [[nodiscard]] virtual int32_t bound_pcpu() const noexcept {
                return -1;
            }
            [[nodiscard]] virtual bool on_bound_pcpu() const noexcept {
                return false;
            }
            [[nodiscard]] virtual uint64_t vmcs_pa() const noexcept {
                return 0;
            }
            [[nodiscard]] virtual hv_vendor backend_vendor() const noexcept {
                return hv_vendor::unknown;
            }
            [[nodiscard]] virtual bool quarantined() const noexcept {
                return false;
            }
            [[nodiscard]] virtual hv_status enter_nested_l2(uint64_t, uint64_t, bool = false,
                                                            uint64_t = 0) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status drain_nested_l2() noexcept {
                return hv_status::ok;
            }
            [[nodiscard]] virtual bool nested_l2_active() const noexcept {
                return false;
            }
            virtual void on_native_bound(lvn_context *, uint64_t * = nullptr, uint32_t * = nullptr) noexcept {}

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
            [[nodiscard]] virtual bool has_typed_backend() const noexcept {
                return false;
            }
            struct native_xcr0_hooks {
                    bool (*peek_dirty)(const hvcpu *, uint64_t &out_xcr0) noexcept;
                    void (*clear_dirty)(hvcpu *) noexcept;
                    void (*mirror)(hvcpu *, uint64_t) noexcept;
            };
            [[nodiscard]] virtual hv_status sync_native_xcr0() noexcept {
                if (!has_typed_backend())
                    return hv_status::ok;
                uint64_t pending_xcr0 = 0;
                if (!peek_pending_native_xcr0(pending_xcr0))
                    return hv_status::ok;
                hv_xstate xs{};
                return get_xstate(xs);
            }
            virtual void mirror_native_xcr0(uint64_t xcr0) noexcept {
                if (_xcr0_hooks && _xcr0_hooks->mirror)
                    _xcr0_hooks->mirror(this, xcr0);
            }
            [[nodiscard]] virtual bool backend_read_extended(lvs_image &) const noexcept {
                return false;
            }
            [[nodiscard]] virtual bool backend_write_extended(const lvs_image &) noexcept {
                return false;
            }
            [[nodiscard]] virtual bool backend_read_register(cpu_register, uint64_t &) const noexcept {
                return false;
            }
            [[nodiscard]] virtual bool backend_write_register(cpu_register, uint64_t) noexcept {
                return false;
            }

            [[nodiscard]] bool init() noexcept;
            [[nodiscard]] lvs_result run(const lvs_ops *) noexcept;

            [[nodiscard]] lvs_result run_with(const lvs_ops *ops, executor execute, void *context) noexcept {
                if (quarantined())
                    return LVS_BAD_STATE;
                return execute ? execute(context, _data, ops) : run(ops);
            }

            [[nodiscard]] bool restore_host(const lvs_ops *) noexcept;

        protected:
            friend class hvcpu_slot;
            [[nodiscard]] lvs_state *legacy_bank() const noexcept {
                return _data;
            }
            [[nodiscard]] bool peek_pending_native_xcr0(uint64_t &out_xcr0) const noexcept {
                return _xcr0_hooks && _xcr0_hooks->peek_dirty && _xcr0_hooks->peek_dirty(this, out_xcr0);
            }
            void clear_pending_native_xcr0() noexcept {
                if (_xcr0_hooks && _xcr0_hooks->clear_dirty)
                    _xcr0_hooks->clear_dirty(this);
            }
            [[nodiscard]] virtual hv_status destroy() noexcept {
                return hv_status::ok;
            }

        private:
            class host_scope;
            [[nodiscard]] bool aligned() const noexcept;
            [[nodiscard]] lvs_result enter(const lvs_ops &) noexcept;
            lvs_state *_data;
            lvn_context *_native{};
            const native_xcr0_hooks *_xcr0_hooks{};
            fbd_bank *_debug{};
            cpu_arch_backend _architecture{};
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
