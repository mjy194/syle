#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "hv_types.hpp"
#include "hvmem.hpp"
#include "detail/scalar_io.hpp"


namespace syle {

    class hv;
    class hvm;
    class vcpu;
    namespace detail {
        class aperture_edit;
        class memory_breakpoints;
    }

    /* Fixed-size heapless storage capacity for placement-constructed hvcpu_impl<Backend>. */
    inline constexpr size_t kHvCpuSlotBytes = 2048;

    // Unified hardware vCPU execution interface.
    // Concrete backend implementations inherit via detail::hvcpu_impl<Backend> and
    // are instantiated in-place inside hvcpu_slot by hv::make_cpu / hv::make_cpu_as.
    // Non-virtual destructor + virtual destroy() avoids operator delete and
    // __cxa_pure_virtual references in freestanding -nostdlib builds.
    class hvcpu {
        public:
            hvcpu() noexcept = default;
            ~hvcpu() noexcept = default;

            hvcpu(const hvcpu &) = delete;
            hvcpu &operator=(const hvcpu &) = delete;
            hvcpu(hvcpu &&) = delete;
            hvcpu &operator=(hvcpu &&) = delete;

            [[nodiscard]] const hvm *domain() const noexcept { return _domain; }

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
            [[nodiscard]] virtual hv_status set_xcr0(uint64_t) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status get_xstate_and_msrs(hv_xstate &, const uint32_t *, uint64_t *,
                                                                size_t) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_xstate_and_msrs(const hv_xstate &, const uint32_t *, const uint64_t *,
                                                                size_t, bool = false) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status set_msr_swap_list(const hv_msr_swap_entry *, size_t,
                                                              const hv_msr_swap_entry *, size_t) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status run(hv_exit &) noexcept {
                return hv_status::unsupported;
            }
            /* Managed CPUs already report scalar PIO from run(). This entry
             * also opts in legacy VM callers with a non-managed CPU. */
            [[nodiscard]] virtual hv_status run_with_io(hv_exit &out) noexcept {
                const auto ready = _io.admission();
                if (ready != hv_status::ok)
                    return ready;
                const auto st = run(out);
                if (st != hv_status::ok)
                    return st;
                return _io.prepare(out, nested_l2_active(),
                                   [this](hv_gprs &r) noexcept { return get_regs(r); });
            }
            [[nodiscard]] virtual hv_status complete_io(hv_io_id id, hv_io_reply reply) noexcept {
                return _io.complete(id, reply, [this](hv_gprs &r) noexcept { return get_regs(r); },
                                    [this](const hv_gprs &r) noexcept { return set_regs(r); });
            }
            [[nodiscard]] bool io_pending() const noexcept { return _io.pending(); }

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
            [[nodiscard]] virtual hv_status sync_nested_l2_vmcs_config(uint64_t,
                                                                       const hv_nested_l2_config &) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status sync_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa, const hv_gprs &gprs,
                                                                const hv_sregs &sregs) noexcept {
                hv_nested_l2_config cfg{};
                cfg.gprs = gprs;
                cfg.sregs = sregs;
                cfg.cr0_read_shadow = sregs.cr0;
                cfg.cr4_read_shadow = sregs.cr4;
                return sync_nested_l2_vmcs_config(l2_exec_vmcs_pa, cfg);
            }
            [[nodiscard]] virtual hv_status get_nested_l2_state(hv_gprs &, hv_sregs &,
                                                                uint32_t * = nullptr,
                                                                uint32_t * = nullptr) const noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status clear_nested_l2_vmcs(uint64_t) noexcept {
                return hv_status::ok;
            }
            [[nodiscard]] virtual hv_status enter_nested_l2(uint64_t, uint64_t, bool = false,
                                                            uint64_t = 0) noexcept {
                return hv_status::unsupported;
            }
            [[nodiscard]] virtual hv_status drain_nested_l2() noexcept {
                return hv_status::ok;
            }
            [[nodiscard]] virtual hv_status invalidate_nested_ept() noexcept {
                return hv_status::ok;
            }
            [[nodiscard]] virtual bool nested_l2_active() const noexcept {
                return false;
            }
            [[nodiscard]] virtual bool has_typed_backend() const noexcept {
                return false;
            }

            // Opaque native context & XCR0 dirty-sync bridge (used by VM exit handlers).
            struct native_xcr0_ops {
                    bool (*peek_dirty)(const void *, uint64_t &out_xcr0) noexcept;
                    void (*clear_dirty)(void *) noexcept;
                    void (*mirror)(void *, uint64_t) noexcept;
            };
            virtual void on_native_bound(void *, uint64_t * = nullptr, uint32_t * = nullptr) noexcept {}
            void bind_native_xcr0(void *ctx, const native_xcr0_ops *ops) noexcept {
                _xcr0_ctx = ctx;
                _xcr0_ops = ops;
            }
            [[nodiscard]] bool has_pending_native_xcr0() const noexcept {
                uint64_t pending_xcr0 = 0;
                return peek_pending_native_xcr0(pending_xcr0);
            }
            [[nodiscard]] virtual hv_status sync_native_xcr0() noexcept {
                if (!has_typed_backend())
                    return hv_status::ok;
                uint64_t pending_xcr0 = 0;
                if (!peek_pending_native_xcr0(pending_xcr0))
                    return hv_status::ok;
                hv_xstate xs{};
                const auto st = get_xstate(xs);
                if (st != hv_status::ok)
                    return st;
                return ((xs.supported_mask & kHvXstateCapXcr0) == 0u) ? hv_status::unsupported : hv_status::ok;
            }
            virtual void mirror_native_xcr0(uint64_t xcr0) noexcept {
                if (_xcr0_ops && _xcr0_ops->mirror)
                    _xcr0_ops->mirror(_xcr0_ctx, xcr0);
            }

        protected:
            friend class hvcpu_slot;
            detail::scalar_io::retirement _io{};
            [[nodiscard]] const detail::memory_breakpoints *breakpoints() const noexcept;
            [[nodiscard]] bool peek_pending_native_xcr0(uint64_t &out_xcr0) const noexcept {
                return _xcr0_ops && _xcr0_ops->peek_dirty && _xcr0_ops->peek_dirty(_xcr0_ctx, out_xcr0);
            }
            void clear_pending_native_xcr0() noexcept {
                if (_xcr0_ops && _xcr0_ops->clear_dirty)
                    _xcr0_ops->clear_dirty(_xcr0_ctx);
            }
            [[nodiscard]] virtual hv_status destroy() noexcept {
                return hv_status::ok;
            }

        private:
            friend class hvm;
            friend class vcpu;
            [[nodiscard]] detail::aperture_edit hold_breakpoint_step() const noexcept;
            const hvm *_domain{};
            void *_xcr0_ctx{};
            const native_xcr0_ops *_xcr0_ops{};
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
