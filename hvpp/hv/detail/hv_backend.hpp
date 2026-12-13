#ifndef SYLE_HV_DETAIL_BACKEND_HPP
#define SYLE_HV_DETAIL_BACKEND_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>

#include "../abi/mmu.hpp"
#include "../hv_types.hpp"
#include "../hvcpu.hpp"
#include "../hvmem.hpp"

namespace syle::detail {

    /* Freestanding placement-new tag (avoids <new> and global operator new conflicts). */
    struct placement_tag {};

}  // namespace syle::detail

inline void *operator new(size_t, void *ptr, syle::detail::placement_tag) noexcept {
    return ptr;
}

inline void operator delete(void *, void *, syle::detail::placement_tag) noexcept {}

namespace syle::detail {

    /* Compile-time contract satisfied by concrete hardware backends (vmx::backend, svm::backend, mocks). */
    template <typename B>
    concept hv_backend = requires(typename B::cpu_state &cpu, const host_ops &host_cfg, const hv_caps &ro_caps,
                                  uint64_t &root_pa, uint64_t &root_token, const hv_gprs &gprs, hv_gprs &out_gprs,
                                  const hv_sregs &sregs, hv_sregs &out_sregs, uint64_t &msr_val,
                                  const hv_cpu_controls &ctrl, const hv_event &ev, hv_exit &ex, hv_caps &caps) {
        { B::vendor } -> std::convertible_to<hv_vendor>;

        /* 1. Physical CPU enablement & probe */
        { B::probe(caps) } noexcept -> std::same_as<hv_status>;
        { B::enable_pcpu(uint32_t{}) } noexcept -> std::same_as<hv_status>;
        { B::disable_pcpu(uint32_t{}) } noexcept -> std::same_as<hv_status>;

        /* 2. Stage-2 MMU bound to this CPU virtualization architecture (EPT / NPT) */
        { B::mmu_init(host_cfg, ro_caps, uint16_t{}, root_pa, root_token) } noexcept -> std::same_as<hv_status>;
        { B::mmu_destroy(uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_map(uint64_t{}, uint64_t{}, uint64_t{}, uint64_t{}, mem_perm{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_unmap(uint64_t{}, uint64_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_protect(uint64_t{}, uint64_t{}, uint64_t{}, mem_perm{}) } noexcept -> std::same_as<hv_status>;
        { B::mmu_flush(uint16_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;

        /* 3. Per-vCPU hardware context (VMCS / VMCB + private nested state) */
        { B::cpu_init(cpu, uint32_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_destroy(cpu) } noexcept -> std::same_as<hv_status>;
        { B::cpu_bind(cpu, uint32_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_unbind(cpu) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_regs(cpu, out_gprs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_regs(cpu, gprs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_sregs(cpu, out_sregs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_sregs(cpu, sregs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_get_msr(cpu, uint32_t{}, msr_val) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_msr(cpu, uint32_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_controls(cpu, ctrl) } noexcept -> std::same_as<hv_status>;
        { B::cpu_inject_event(cpu, ev) } noexcept -> std::same_as<hv_status>;
        { B::cpu_request_irq_window(cpu, bool{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_run(cpu, ex) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_host_ops = requires(typename B::cpu_state &cpu, const host_ops &ops) {
        { B::cpu_set_host_ops(cpu, ops) } noexcept -> std::same_as<void>;
    };

    template <typename B>
    concept has_cpu_xstate = requires(typename B::cpu_state &cpu, const hv_xstate &in_xs, hv_xstate &out_xs) {
        { B::cpu_get_xstate(cpu, out_xs) } noexcept -> std::same_as<hv_status>;
        { B::cpu_set_xstate(cpu, in_xs) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_msr_swap_list = requires(typename B::cpu_state &cpu, const hv_msr_swap_entry *entries) {
        { B::cpu_set_msr_swap_list(cpu, entries, size_t{}, entries, size_t{}) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_can_bind = requires(const typename B::cpu_state &cpu) {
        { B::cpu_can_bind(cpu, uint32_t{}) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_nested_boundary = requires(typename B::cpu_state &cpu, const typename B::cpu_state &ccpu) {
        { B::cpu_nested_enter_l2(cpu, uint64_t{}, uint64_t{}, bool{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
        { B::cpu_nested_drain_l2(cpu) } noexcept -> std::same_as<hv_status>;
        { B::cpu_nested_l2_active(ccpu) } noexcept -> std::same_as<bool>;
    };

    template <typename B>
    concept has_cpu_vmcs_pa = requires(const typename B::cpu_state &ccpu) {
        { B::cpu_vmcs_pa(ccpu) } noexcept -> std::same_as<uint64_t>;
    };

    template <typename B>
    concept has_cpu_on_bound_pcpu = requires(const typename B::cpu_state &ccpu) {
        { B::cpu_on_bound_pcpu(ccpu) } noexcept -> std::same_as<bool>;
    };

    template <typename B>
    concept has_cpu_is_quarantined = requires(const typename B::cpu_state &ccpu) {
        { B::cpu_is_quarantined(ccpu) } noexcept -> std::same_as<bool>;
    };

    template <typename B>
    concept has_cpu_unbind_for_destroy = requires(typename B::cpu_state &cpu) {
        { B::cpu_unbind_for_destroy(cpu) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_native_ctx = requires(typename B::cpu_state &cpu, void *native) {
        { B::cpu_set_native_ctx(cpu, native) } noexcept -> std::same_as<void>;
    };

    /* Optional compile-time contract for managed external-backing Stage-2 spaces. */
    template <typename B>
    concept has_managed_stage2 = requires(uint32_t &slot_out, uint32_t slot, unsigned bits,
                                          const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                          uint64_t &root_pa, uint64_t &root_token, abi::hv_mmu &mmu_out,
                                          uint64_t gpa, abi::hv_mmu_map &map_out) {
        { B::mmu_managed_acquire(slot_out) } noexcept -> std::same_as<hv_status>;
        { B::mmu_managed_init(slot, bits, tables, ctrl, root_pa, root_token) } noexcept -> std::same_as<hv_status>;
        { B::mmu_managed_borrow(slot, mmu_out) } noexcept -> std::same_as<hv_status>;
        { B::mmu_managed_revoke(slot) } noexcept -> std::same_as<void>;
        { B::mmu_managed_can_edit(slot) } noexcept -> std::same_as<bool>;
        { B::mmu_managed_translate(slot, gpa, map_out) } noexcept -> std::same_as<abi::hv_mmu_rc>;
        { B::mmu_managed_root_token(slot) } noexcept -> std::same_as<uint64_t>;
        { B::mmu_managed_accepts_vcpu(slot) } noexcept -> std::same_as<bool>;
        { B::mmu_managed_close(slot) } noexcept -> std::same_as<hv_status>;
        { B::mmu_managed_release(slot) } noexcept -> std::same_as<hv_status>;
    };

    /* Internal Stage-2 MMU dispatch table owned by value per hv and hvmem instance. */
    struct mmu_dispatch {
            hv_status (*init)(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                              uint64_t &root_token) noexcept {};
            hv_status (*destroy)(uint64_t root_pa) noexcept {};
            hv_status (*map)(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*unmap)(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {};
            hv_status (*protect)(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*flush)(uint16_t space_id, uint64_t root_token) noexcept {};

            hv_status (*managed_acquire)(uint32_t &out_slot) noexcept {};
            hv_status (*managed_init)(uint32_t slot, unsigned phys_addr_bits, const stage2_table_ops &tables,
                                      const stage2_control_ops &ctrl, uint64_t &out_root_pa,
                                      uint64_t &out_root_token) noexcept {};
            hv_status (*managed_borrow)(uint32_t slot, abi::hv_mmu &out) noexcept {};
            void (*managed_revoke)(uint32_t slot) noexcept {};
            bool (*managed_can_edit)(uint32_t slot) noexcept {};
            abi::hv_mmu_rc (*managed_translate)(uint32_t slot, uint64_t gpa, abi::hv_mmu_map &out) noexcept {};
            uint64_t (*managed_root_token)(uint32_t slot) noexcept {};
            bool (*managed_accepts_vcpu)(uint32_t slot) noexcept {};
            hv_status (*managed_close)(uint32_t slot) noexcept {};
            hv_status (*managed_release)(uint32_t slot) noexcept {};
    };

    template <hv_backend Backend>
    constexpr mmu_dispatch make_mmu_dispatch() noexcept {
        mmu_dispatch d{
            &Backend::mmu_init,
            &Backend::mmu_destroy,
            &Backend::mmu_map,
            &Backend::mmu_unmap,
            &Backend::mmu_protect,
            &Backend::mmu_flush,
        };
        if constexpr (has_managed_stage2<Backend>) {
            d.managed_acquire = &Backend::mmu_managed_acquire;
            d.managed_init = &Backend::mmu_managed_init;
            d.managed_borrow = &Backend::mmu_managed_borrow;
            d.managed_revoke = &Backend::mmu_managed_revoke;
            d.managed_can_edit = &Backend::mmu_managed_can_edit;
            d.managed_translate = &Backend::mmu_managed_translate;
            d.managed_root_token = &Backend::mmu_managed_root_token;
            d.managed_accepts_vcpu = &Backend::mmu_managed_accepts_vcpu;
            d.managed_close = &Backend::mmu_managed_close;
            d.managed_release = &Backend::mmu_managed_release;
        }
        return d;
    }

    /* Single shared template implementation of hvcpu state machine over any hv_backend. */
    template <hv_backend Backend>
    class hvcpu_impl final : public hvcpu {
        public:
            hvcpu_impl() noexcept : hvcpu(nullptr) {}

            [[nodiscard]] hv_status init_backend(uint32_t id, const hvmem &mem,
                                                 const host_ops &host = {}) noexcept {
                if (!mem.valid())
                    return hv_status::invalid_arg;
                _vcpu_id = id;
                const auto st = Backend::cpu_init(_state, id, mem.root_token());
                if (st != hv_status::ok)
                    return st;
                if constexpr (has_cpu_host_ops<Backend>)
                    Backend::cpu_set_host_ops(_state, host);
                _initialized = true;
                return hv_status::ok;
            }

            hv_status bind_pcpu(uint32_t pcpu_id) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (_bound_pcpu == static_cast<int32_t>(pcpu_id))
                    return hv_status::ok;
                if (_pcpu_pinned && _bound_pcpu >= 0)
                    return hv_status::busy;
                if constexpr (has_cpu_can_bind<Backend>) {
                    const auto pre = Backend::cpu_can_bind(_state, pcpu_id);
                    if (pre != hv_status::ok)
                        return pre;
                }
                const int32_t prev_pcpu = _bound_pcpu;
                if (_bound_pcpu >= 0) {
                    const auto ust = Backend::cpu_unbind(_state);
                    if (ust != hv_status::ok) {
                        if (ust != hv_status::busy)
                            _quarantined = true;
                        return ust;
                    }
                    _bound_pcpu = -1;
                }
                const auto st = Backend::cpu_bind(_state, pcpu_id);
                if (st == hv_status::ok) {
                    _bound_pcpu = static_cast<int32_t>(pcpu_id);
                } else if (st == hv_status::hw_fault) {
                    // Hardware fault during bind may leave a VMCS allocated or uncleared on hardware:
                    // quarantine this vCPU so only destroy() cleanup/retry is permitted.
                    _quarantined = true;
                } else if (prev_pcpu >= 0) {
                    // Migration unbound prev_pcpu before target bind failed (e.g. target AP busy):
                    // restore prev_pcpu so the vCPU never silently loses its binding; quarantine if
                    // restoring the prior binding also fails.
                    const auto rst = Backend::cpu_bind(_state, static_cast<uint32_t>(prev_pcpu));
                    if (rst == hv_status::ok) {
                        _bound_pcpu = prev_pcpu;
                    } else {
                        _quarantined = true;
                        if (rst == hv_status::hw_fault)
                            return hv_status::hw_fault;
                    }
                }
                return st;
            }

            hv_status unbind_pcpu() noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (_bound_pcpu < 0)
                    return hv_status::ok;
                if (_pcpu_pinned)
                    return hv_status::busy;
                const auto st = Backend::cpu_unbind(_state);
                if (st != hv_status::ok) {
                    if (st != hv_status::busy)
                        _quarantined = true;
                    return st;
                }
                _bound_pcpu = -1;
                return hv_status::ok;
            }

            hv_status pin_pcpu(bool pinned) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (pinned && _bound_pcpu < 0)
                    return hv_status::invalid_state;
                _pcpu_pinned = pinned;
                return hv_status::ok;
            }

            bool pcpu_pinned() const noexcept override {
                return _pcpu_pinned;
            }

            hv_status get_regs(hv_gprs &out) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_get_regs(const_cast<typename Backend::cpu_state &>(_state), out);
            }

            hv_status set_regs(const hv_gprs &in) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_set_regs(_state, in);
            }

            hv_status get_sregs(hv_sregs &out) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_get_sregs(const_cast<typename Backend::cpu_state &>(_state), out);
            }

            hv_status set_sregs(const hv_sregs &in) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_set_sregs(_state, in);
            }

            hv_status get_msr(uint32_t msr, uint64_t &val) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_get_msr(const_cast<typename Backend::cpu_state &>(_state), msr, val);
            }

            hv_status set_msr(uint32_t msr, uint64_t val) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_set_msr(_state, msr, val);
            }

            hv_status set_controls(const hv_cpu_controls &ctrl) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                const auto st = Backend::cpu_set_controls(_state, ctrl);
                if constexpr (has_cpu_is_quarantined<Backend>) {
                    if (st == hv_status::hw_fault && Backend::cpu_is_quarantined(_state))
                        _quarantined = true;
                }
                return st;
            }

            hv_status inject_event(const hv_event &ev) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_inject_event(_state, ev);
            }

            hv_status request_irq_window(bool enable) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return Backend::cpu_request_irq_window(_state, enable);
            }

            hv_status get_xstate(hv_xstate &out) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_xstate<Backend>) {
                    const auto st = Backend::cpu_get_xstate(const_cast<typename Backend::cpu_state &>(_state), out);
                    if (st != hv_status::ok)
                        return st;
                    uint64_t pending_xcr0 = 0;
                    if (peek_pending_native_xcr0(pending_xcr0)) {
                        if (out.xcr0 != pending_xcr0) {
                            hv_xstate updated = out;
                            updated.xcr0 = pending_xcr0;
                            const auto wst =
                                Backend::cpu_set_xstate(const_cast<typename Backend::cpu_state &>(_state), updated);
                            if (wst != hv_status::ok)
                                return wst;
                            out.xcr0 = pending_xcr0;
                        }
                        const_cast<hvcpu_impl *>(this)->clear_pending_native_xcr0();
                    }
                    return hv_status::ok;
                } else {
                    return hv_status::unsupported;
                }
            }

            hv_status set_xstate(const hv_xstate &in) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_xstate<Backend>) {
                    const auto st = Backend::cpu_set_xstate(_state, in);
                    if (st == hv_status::ok && (in.supported_mask & kHvXstateCapXcr0) != 0u)
                        mirror_native_xcr0(in.xcr0);
                    return st;
                } else {
                    return hv_status::unsupported;
                }
            }

            hv_status set_msr_swap_list(const hv_msr_swap_entry *entry_load, size_t entry_count,
                                        const hv_msr_swap_entry *exit_store, size_t exit_count) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_msr_swap_list<Backend>) {
                    const auto st =
                        Backend::cpu_set_msr_swap_list(_state, entry_load, entry_count, exit_store, exit_count);
                    if constexpr (has_cpu_is_quarantined<Backend>) {
                        if (st == hv_status::hw_fault && Backend::cpu_is_quarantined(_state))
                            _quarantined = true;
                    }
                    return st;
                } else {
                    return hv_status::unsupported;
                }
            }

            hv_status enter_nested_l2(uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa, bool shadowing = false,
                                      uint64_t shadow_pa = 0) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_nested_boundary<Backend>)
                    return Backend::cpu_nested_enter_l2(_state, l1_vmcs_gpa, l2_exec_vmcs_pa, shadowing, shadow_pa);
                else
                    return hv_status::unsupported;
            }

            hv_status drain_nested_l2() noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized)
                    return hv_status::ok;
                if constexpr (has_cpu_nested_boundary<Backend>)
                    return Backend::cpu_nested_drain_l2(_state);
                else
                    return hv_status::ok;
            }

            bool nested_l2_active() const noexcept override {
                if (!_initialized)
                    return false;
                if constexpr (has_cpu_nested_boundary<Backend>)
                    return Backend::cpu_nested_l2_active(_state);
                else
                    return false;
            }

            void on_native_bound(lvn_context *native, uint64_t *gpr = nullptr,
                                 uint32_t *resume = nullptr) noexcept override {
                if constexpr (has_cpu_native_ctx<Backend>) {
                    Backend::cpu_set_native_ctx(_state, native);
                } else {
                    (void)native;
                }
                if constexpr (requires(typename Backend::cpu_state &st, uint64_t *g) {
                                  { Backend::cpu_set_native_gpr(st, g) } noexcept -> std::same_as<void>;
                              }) {
                    Backend::cpu_set_native_gpr(_state, gpr);
                } else {
                    (void)gpr;
                }
                if constexpr (requires(typename Backend::cpu_state &st, uint32_t *r) {
                                  { Backend::cpu_set_native_resume(st, r) } noexcept -> std::same_as<void>;
                              }) {
                    Backend::cpu_set_native_resume(_state, resume);
                } else {
                    (void)resume;
                }
            }

            bool has_typed_backend() const noexcept override {
                return _initialized;
            }

            bool backend_read_register(cpu_register reg, uint64_t &out) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked || !_initialized || quarantined())
                    return false;
                if (reg == CPU_XCR0) {
                    if constexpr (has_cpu_xstate<Backend>) {
                        hv_xstate xs{};
                        if (Backend::cpu_get_xstate(const_cast<typename Backend::cpu_state &>(_state), xs) !=
                            hv_status::ok)
                            return false;
                        out = xs.xcr0;
                        return true;
                    }
                    return false;
                }
                if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
                    constexpr uint32_t kMsrIds[6] = {
                        0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
                    };
                    return Backend::cpu_get_msr(const_cast<typename Backend::cpu_state &>(_state),
                                                kMsrIds[reg - CPU_STAR], out) == hv_status::ok;
                }
                return false;
            }

            bool backend_write_register(cpu_register reg, uint64_t value) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked || !_initialized || quarantined())
                    return false;
                if (reg == CPU_XCR0) {
                    if constexpr (has_cpu_xstate<Backend>) {
                        hv_xstate xs{};
                        if (Backend::cpu_get_xstate(_state, xs) != hv_status::ok)
                            return false;
                        xs.xcr0 = value;
                        return Backend::cpu_set_xstate(_state, xs) == hv_status::ok;
                    }
                    return false;
                }
                if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
                    constexpr uint32_t kMsrIds[6] = {
                        0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
                    };
                    return Backend::cpu_set_msr(_state, kMsrIds[reg - CPU_STAR], value) == hv_status::ok;
                }
                return false;
            }

            bool backend_read_extended(lvs_image &image) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked || !_initialized || quarantined())
                    return false;
                if constexpr (has_cpu_xstate<Backend>) {
                    hv_xstate xs{};
                    if (Backend::cpu_get_xstate(const_cast<typename Backend::cpu_state &>(_state), xs) !=
                        hv_status::ok)
                        return false;
                    for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                        image.fx[i] = xs.fxsave[i];
                    for (size_t i = 0; i < 8u; ++i)
                        image.fx[512u + i] = static_cast<uint8_t>((xs.xstate_bv >> (i * 8u)) & 0xffu);
                    for (size_t i = 520u; i < sizeof(image.fx); ++i)
                        image.fx[i] = 0u;
                } else {
                    return false;
                }
                constexpr uint32_t kMsrIds[6] = {
                    0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
                };
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
                    if (Backend::cpu_get_msr(const_cast<typename Backend::cpu_state &>(_state), kMsrIds[i],
                                                image.msr[i]) != hv_status::ok)
                        return false;
                }
                return true;
            }

            bool backend_write_extended(const lvs_image &image) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked || !_initialized || quarantined())
                    return false;
                if constexpr (has_cpu_xstate<Backend>) {
                    for (size_t i = 520u; i < sizeof(image.fx); ++i) {
                        if (image.fx[i] != 0u)
                            return false;
                    }
                    uint64_t bv = 0u;
                    for (size_t i = 0; i < 8u; ++i)
                        bv |= static_cast<uint64_t>(image.fx[512u + i]) << (i * 8u);
                    if ((bv & ~kHvXstateLegacyBvMask) != 0u)
                        return false;
                    hv_xstate xs{};
                    if (Backend::cpu_get_xstate(_state, xs) != hv_status::ok)
                        return false;
                    for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                        xs.fxsave[i] = image.fx[i];
                    xs.xstate_bv = bv;
                    if (Backend::cpu_set_xstate(_state, xs) != hv_status::ok)
                        return false;
                } else {
                    return false;
                }
                constexpr uint32_t kMsrIds[6] = {
                    0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
                };
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
                    if (Backend::cpu_set_msr(_state, kMsrIds[i], image.msr[i]) != hv_status::ok)
                        return false;
                }
                return true;
            }

            hv_status run(hv_exit &out_exit) noexcept override {
                uint8_t expected = kStateIdle;
                if (!__atomic_compare_exchange_n(&_running, &expected, kStateRunning, false, __ATOMIC_ACQ_REL,
                                                 __ATOMIC_ACQUIRE))
                    return hv_status::busy;
                if (!_initialized || quarantined()) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::invalid_state;
                }
                if (_bound_pcpu < 0) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::not_bound;
                }
                const auto xst = sync_pending_native_xcr0_locked();
                if (xst != hv_status::ok) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return xst;
                }
                const auto st = Backend::cpu_run(_state, out_exit);
                if (st == hv_status::host_dirty)
                    _quarantined = true;
                __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                return st;
            }

            hv_status run_with_enter(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept override {
                if (!enter_override)
                    return run(out_exit);
                uint8_t expected = kStateIdle;
                if (!__atomic_compare_exchange_n(&_running, &expected, kStateRunning, false, __ATOMIC_ACQ_REL,
                                                 __ATOMIC_ACQUIRE))
                    return hv_status::busy;
                if (!_initialized || quarantined()) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::invalid_state;
                }
                if (_bound_pcpu < 0) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::not_bound;
                }
                const auto xst = sync_pending_native_xcr0_locked();
                if (xst != hv_status::ok) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return xst;
                }
                hv_status st = hv_status::unsupported;
                if constexpr (requires(typename Backend::cpu_state &st_ref, hv_exit &ex_ref,
                                       bool (*fn)(void *)) {
                                  { Backend::cpu_run_with_enter(st_ref, ex_ref, fn) } -> std::same_as<hv_status>;
                              }) {
                    st = Backend::cpu_run_with_enter(_state, out_exit, enter_override);
                } else {
                    st = Backend::cpu_run(_state, out_exit);
                }
                if (st == hv_status::host_dirty)
                    _quarantined = true;
                __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                return st;
            }

            uint32_t vcpu_id() const noexcept override {
                return _vcpu_id;
            }

            int32_t bound_pcpu() const noexcept override {
                return _bound_pcpu;
            }

            bool on_bound_pcpu() const noexcept override {
                if (!_initialized || _bound_pcpu < 0)
                    return false;
                if constexpr (has_cpu_on_bound_pcpu<Backend>) {
                    return Backend::cpu_on_bound_pcpu(_state);
                } else {
                    return true;
                }
            }

            uint64_t vmcs_pa() const noexcept override {
                if constexpr (has_cpu_vmcs_pa<Backend>) {
                    return Backend::cpu_vmcs_pa(_state);
                } else {
                    return 0;
                }
            }

            hv_vendor backend_vendor() const noexcept override {
                return Backend::vendor;
            }

            bool quarantined() const noexcept override {
                if (_quarantined)
                    return true;
                if constexpr (has_cpu_is_quarantined<Backend>)
                    return Backend::cpu_is_quarantined(_state);
                return false;
            }

            typename Backend::cpu_state &state() noexcept {
                return _state;
            }

        private:
            static constexpr uint8_t kStateIdle = 0;
            static constexpr uint8_t kStateRunning = 1;
            static constexpr uint8_t kStateTransition = 2;

            struct transition_guard final {
                    uint8_t *state;
                    bool locked{false};
                    explicit transition_guard(uint8_t *s) noexcept : state(s) {
                        uint8_t expected = kStateIdle;
                        locked = __atomic_compare_exchange_n(state, &expected, kStateTransition, false,
                                                             __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                    }
                    ~transition_guard() noexcept {
                        if (locked)
                            __atomic_store_n(state, kStateIdle, __ATOMIC_RELEASE);
                    }
                    transition_guard(const transition_guard &) = delete;
                    transition_guard &operator=(const transition_guard &) = delete;
            };

            [[nodiscard]] hv_status sync_pending_native_xcr0_locked() noexcept {
                if constexpr (has_cpu_xstate<Backend>) {
                    uint64_t pending_xcr0 = 0;
                    if (!peek_pending_native_xcr0(pending_xcr0))
                        return hv_status::ok;
                    hv_xstate xs{};
                    const auto gst = Backend::cpu_get_xstate(_state, xs);
                    if (gst != hv_status::ok)
                        return gst;
                    if (xs.xcr0 != pending_xcr0) {
                        xs.xcr0 = pending_xcr0;
                        const auto sst = Backend::cpu_set_xstate(_state, xs);
                        if (sst != hv_status::ok)
                            return sst;
                    }
                    clear_pending_native_xcr0();
                }
                return hv_status::ok;
            }

            hv_status destroy() noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized)
                    return hv_status::ok;
                if constexpr (has_cpu_nested_boundary<Backend>) {
                    if (Backend::cpu_nested_l2_active(_state))
                        return hv_status::busy;
                }
                if (_bound_pcpu >= 0) {
                    hv_status ust = hv_status::ok;
                    if constexpr (has_cpu_unbind_for_destroy<Backend>)
                        ust = Backend::cpu_unbind_for_destroy(_state);
                    else
                        ust = Backend::cpu_unbind(_state);
                    if (ust != hv_status::ok) {
                        // Failed unbind may have left hardware state partially torn down:
                        // quarantine this vCPU so only destroy() retry is permitted.
                        if (ust != hv_status::busy)
                            _quarantined = true;
                        return ust;
                    }
                    _bound_pcpu = -1;
                }
                const auto dst = Backend::cpu_destroy(_state);
                if (dst != hv_status::ok) {
                    if (dst != hv_status::busy)
                        _quarantined = true;
                    return dst;
                }
                _pcpu_pinned = false;
                _initialized = false;
                _quarantined = false;
                using state_t = typename Backend::cpu_state;
                _state.~state_t();
                return hv_status::ok;
            }

            typename Backend::cpu_state _state{};
            uint32_t _vcpu_id{};
            int32_t _bound_pcpu{-1};
            bool _initialized{};
            bool _quarantined{};
            bool _pcpu_pinned{};
            mutable uint8_t _running{kStateIdle};
    };

}  // namespace syle::detail

#endif /* SYLE_HV_DETAIL_BACKEND_HPP */
