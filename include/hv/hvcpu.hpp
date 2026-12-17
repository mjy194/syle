#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "hv_types.hpp"


namespace syle {

    class hv;
    class hvm;
    struct hv_nested_l2_config;
    class vcpu;
    struct nested_vcpu_orchestrator;
    namespace detail {
        class aperture_edit;
    }

    // Unified hardware vCPU execution interface.
    // Concrete backend implementations inherit via detail::hvcpu_impl<Backend> and
    // are instantiated in the owning HVM's fixed backing by the selected HV factory.
    // Non-virtual destructor + virtual destroy() avoids operator delete and
    // __cxa_pure_virtual references in freestanding -nostdlib builds.
    class hvcpu {
        public:
            hvcpu() noexcept;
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
            [[nodiscard]] virtual hv_status run_with_io(hv_exit &out) noexcept;
            [[nodiscard]] virtual hv_status complete_io(hv_io_id id, hv_io_reply reply) noexcept;
            [[nodiscard]] bool io_pending() const noexcept;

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
            // Retained for the in-tree nested boundary until its existing consumer is migrated.
            [[nodiscard]] virtual hv_status sync_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa, const hv_gprs &gprs,
                                                                const hv_sregs &sregs) noexcept;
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
            // Internal PIO bridge. Typed backends supply register operations
            // usable under their transition guard; VM code never sees the ticket state.
            enum class pio_source : uint8_t { serial, typed };
            struct pio_ops {
                    void *ctx;
                    hv_status (*read)(void *, hv_gprs &) noexcept;
                    hv_status (*commit)(void *, const hv_gprs &) noexcept;
            };
            [[nodiscard]] hv_status pio_admission() const noexcept;
            [[nodiscard]] hv_status prepare_pio(hv_exit &, bool nested, pio_source, const pio_ops &) noexcept;
            [[nodiscard]] hv_status retire_pio(hv_io_id, hv_io_reply, const pio_ops &) noexcept;
            [[nodiscard]] detail::aperture_edit hold_breakpoint_step(bool *enabled = nullptr) const noexcept;
            [[nodiscard]] hv_status observe_breakpoint(hv_exit &ex, const detail::aperture_edit &edit) const noexcept;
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
            [[nodiscard]] hv_status bind_for_run(uint32_t pcpu_id) noexcept;
            [[nodiscard]] hv_status run_on(uint32_t pcpu_id, hv_exit &out) noexcept;
            // Architected SIPI CS:RIP state, on the target's bound host core.
            [[nodiscard]] hv_status install_startup_vector(uint8_t vector, bool &rollback_failed) noexcept;
            friend struct nested_vcpu_orchestrator;
            // Existing VMX context is borrowed only for the synchronous
            // exit. No raw VMCS object or new nested type is made public.
            [[nodiscard]] virtual hv_status finish_nested_l2(const hv_exit &, void *,
                bool (*)(const void *, uint32_t, uint64_t &) noexcept,
                bool (*)(void *, uint32_t, uint64_t) noexcept,
                uint64_t (*)(const void *) noexcept, bool (*)(void *) noexcept) noexcept {
                return hv_status::unsupported;
            }

            // Private nested-entry seam: the VM supplies its already-bound
            // reader and clock. VMX interprets and applies the entry state.
            struct nested_entry_source {
                    const void *context;
                    bool (*peek)(const void *, uint32_t field, uint64_t &value) noexcept;
                    uint64_t (*current_gpa)(const void *) noexcept;
            };
            struct nested_entry_clock {
                    bool &armed;
                    uint64_t &deadline;
                    bool enabled;
                    bool extended;
                    uint32_t shift;
                    uint64_t (*read)() noexcept;
                    bool (*remaining)(bool extended, bool enabled, uint64_t deadline, uint64_t now,
                                      uint64_t &ticks) noexcept;
            };

            [[nodiscard]] hv_status prepare_nested_entry(uint64_t l2_exec_pa, const hv_gprs &gprs,
                                                          const hv_sregs &sregs, const nested_entry_source &source,
                                                          const nested_entry_clock &clock) noexcept;
            [[nodiscard]] hv_status resume_timed_nested_entry(uint64_t l2_exec_pa, const hv_gprs &gprs,
                                                               const hv_sregs &sregs, uint32_t activity,
                                                               uint32_t interruptibility, uint64_t ticks,
                                                               const nested_entry_source &source) noexcept;
            class pio_retirement;
            [[nodiscard]] pio_retirement &io_state() noexcept;
            [[nodiscard]] const pio_retirement &io_state() const noexcept;
            [[nodiscard]] pio_ops serial_pio_ops() noexcept;
            alignas(8) std::byte _io_storage[32];
            const hvm *_domain{};
            void *_xcr0_ctx{};
            const native_xcr0_ops *_xcr0_ops{};
    };

}  // namespace syle
#endif
