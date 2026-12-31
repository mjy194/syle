#ifndef SYLE_HV_BACKEND_HV_BACKEND_HPP
#define SYLE_HV_BACKEND_HV_BACKEND_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <hv/hv.hpp>
#include <hv/hv_types.hpp>
#include <hv/vp.hpp>

#include "../../support/aperture_gate.hpp"
#include "../mmu.hpp"

namespace syle {

    /* Detect CPU hardware virtualization vendor from CPUID leaves (x86-64). */
    inline hv_vendor detect_host_vendor() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
        const bool is_intel = (ebx == 0x756e6547u && edx == 0x49656e69u && ecx == 0x6c65746eu);
        const bool is_amd = (ebx == 0x68747541u && edx == 0x69746e65u && ecx == 0x444d4163u);
        if (is_intel) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
            return (ecx & (1u << 5)) ? hv_vendor::intel_vmx : hv_vendor::unknown;
        }
        if (is_amd) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
            return (ecx & (1u << 2)) ? hv_vendor::amd_svm : hv_vendor::unknown;
        }
#endif
        return hv_vendor::unknown;
    }

    /* Detect CPU physical address width from CPUID leaf 0x80000008 (x86-64). */
    inline uint8_t detect_phys_addr_bits() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
        if (eax >= 0x80000008u) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
            const uint8_t bits = static_cast<uint8_t>(eax & 0xffu);
            if (bits >= 36u && bits <= 52u)
                return bits;
        }
#endif
        return 48u;
    }

}  // namespace syle

namespace syle {
    struct hv_nested_l2_ctx;
}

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

    // The domain supplies fixed aligned storage; each backend proves its implementation fits.
    inline constexpr size_t kDomainVpBackingBytes = 2048u;
    inline constexpr size_t kDomainVpBackingAlign = 64u;

    /* Internal Stage-2 MMU dispatch table owned by value per hv and slat instance. */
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
            hv_status (*managed_borrow)(uint32_t slot, hv_mmu &out) noexcept {};
            void (*managed_revoke)(uint32_t slot) noexcept {};
            bool (*managed_can_edit)(uint32_t slot) noexcept {};
            hv_mmu_rc (*managed_translate)(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept {};
            uint64_t (*managed_root_token)(uint32_t slot) noexcept {};
            bool (*managed_accepts_vcpu)(uint32_t slot) noexcept {};
            uint32_t (*managed_generation)(uint32_t slot) noexcept {};
            hv_status (*managed_close)(uint32_t slot) noexcept {};
            hv_status (*managed_release)(uint32_t slot) noexcept {};
    };

}  // namespace syle::detail

namespace syle::detail {

    /* Freestanding placement-new tag (avoids <new> and global operator new conflicts). */
    struct placement_tag {};

}  // namespace syle::detail

inline void *operator new(size_t, void *ptr, syle::detail::placement_tag) noexcept {
    return ptr;
}

inline void operator delete(void *, void *, syle::detail::placement_tag) noexcept {}

namespace syle::detail {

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
    concept has_cpu_nested_ept_ops = requires(typename B::cpu_state &cpu) {
        { B::cpu_nested_invalidate_ept(cpu) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_nested_vmcs_clear_op = requires(typename B::cpu_state &cpu) {
        { B::cpu_nested_clear_l2_vmcs(cpu, uint64_t{}) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_nested_vmcs_ctx_ops =
        requires(typename B::cpu_state &cpu, const typename B::cpu_state &ccpu, const hv_nested_l2_ctx &ctx, hv_gprs &g,
                 hv_sregs &s, uint32_t *act, uint32_t *intr) {
            { B::cpu_nested_sync_l2_vmcs_ctx(cpu, uint64_t{}, ctx) } noexcept -> std::same_as<hv_status>;
            { B::cpu_nested_get_l2_state(ccpu, g, s, act, intr) } noexcept -> std::same_as<hv_status>;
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
    concept has_cpu_scalar_pio_commit = requires(typename B::cpu_state &cpu) {
        { B::cpu_commit_scalar_pio(cpu, uint64_t{}, uint64_t{}) } noexcept -> std::same_as<hv_status>;
    };

    template <typename B>
    concept has_cpu_native_ctx = requires(typename B::cpu_state &cpu, void *native) {
        { B::cpu_set_native_ctx(cpu, native) } noexcept -> std::same_as<void>;
    };

    /* Optional compile-time contract for managed external-backing Stage-2 spaces. */
    template <typename B>
    concept has_managed_stage2 =
        requires(uint32_t &slot_out, uint32_t slot, unsigned bits, const stage2_table_ops &tables,
                 const stage2_control_ops &ctrl, uint64_t &root_pa, uint64_t &root_token, hv_mmu &mmu_out, uint64_t gpa,
                 hv_mmu_map &map_out) {
            { B::mmu_managed_acquire(slot_out) } noexcept -> std::same_as<hv_status>;
            { B::mmu_managed_init(slot, bits, tables, ctrl, root_pa, root_token) } noexcept -> std::same_as<hv_status>;
            { B::mmu_managed_borrow(slot, mmu_out) } noexcept -> std::same_as<hv_status>;
            { B::mmu_managed_revoke(slot) } noexcept -> std::same_as<void>;
            { B::mmu_managed_can_edit(slot) } noexcept -> std::same_as<bool>;
            { B::mmu_managed_translate(slot, gpa, map_out) } noexcept -> std::same_as<hv_mmu_rc>;
            { B::mmu_managed_root_token(slot) } noexcept -> std::same_as<uint64_t>;
            { B::mmu_managed_accepts_vcpu(slot) } noexcept -> std::same_as<bool>;
            { B::mmu_managed_close(slot) } noexcept -> std::same_as<hv_status>;
            { B::mmu_managed_release(slot) } noexcept -> std::same_as<hv_status>;
        };

    template <hv_backend Backend>
    constexpr mmu_dispatch make_mmu_dispatch() noexcept {
        mmu_dispatch d{
            &Backend::mmu_init,  &Backend::mmu_destroy, &Backend::mmu_map,
            &Backend::mmu_unmap, &Backend::mmu_protect, &Backend::mmu_flush,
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
            if constexpr (requires(uint32_t slot) {
                              { Backend::mmu_managed_generation(slot) } noexcept -> std::same_as<uint32_t>;
                          }) {
                d.managed_generation = &Backend::mmu_managed_generation;
            }
            d.managed_close = &Backend::mmu_managed_close;
            d.managed_release = &Backend::mmu_managed_release;
        }
        return d;
    }

    template <hv_backend Backend>
    inline constexpr mmu_dispatch backend_mmu_dispatch = make_mmu_dispatch<Backend>();

    /* Single shared template implementation of vp state machine over any hv_backend. */
    template <hv_backend Backend>
    class vp_impl final : public vp {
        public:
            vp_impl() noexcept : vp() {}

            [[nodiscard]] hv_status init_backend(uint32_t id, uint64_t root_token, const host_ops &host) noexcept {
                _vcpu_id = id;
                const auto st = Backend::cpu_init(_state, id, root_token);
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

            hv_status migrate_pcpu(uint32_t target) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (_bound_pcpu < 0)
                    return hv_status::not_bound;
                if (const auto st = pio_admission(); st != hv_status::ok)
                    return st;
                if (target == static_cast<uint32_t>(_bound_pcpu))
                    return hv_status::ok;
                if constexpr (requires { Backend::cpu_migrate(_state, target, _bound_pcpu); }) {
                    const auto st = Backend::cpu_migrate(_state, target, _bound_pcpu);
                    if (st == hv_status::ok)
                        _pcpu_pinned = true;
                    else if (st == hv_status::hw_fault)
                        _quarantined = true;
                    return st;
                }
                return hv_status::unsupported;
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

            hv_status set_tpr_threshold(uint8_t threshold) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (requires(typename Backend::cpu_state &st, uint8_t thr) {
                                  { Backend::cpu_set_tpr_threshold(st, thr) } noexcept -> std::same_as<hv_status>;
                              }) {
                    return Backend::cpu_set_tpr_threshold(_state, threshold);
                }
                return hv_status::unsupported;
            }

            hv_status get_xstate(hv_xstate &out) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return get_xstate_locked(out);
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

            hv_status set_xcr0(uint64_t xcr0) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_xstate<Backend>) {
                    hv_xstate xs{};
                    const auto gst = Backend::cpu_get_xstate(_state, xs);
                    if (gst != hv_status::ok)
                        return gst;
                    if ((xs.supported_mask & kHvXstateCapXcr0) == 0u)
                        return hv_status::unsupported;
                    xs.xcr0 = xcr0;
                    const auto sst = Backend::cpu_set_xstate(_state, xs);
                    if (sst == hv_status::ok)
                        mirror_native_xcr0(xcr0);
                    return sst;
                } else {
                    return hv_status::unsupported;
                }
            }

            hv_status get_xstate_and_msrs(hv_xstate &out_xs, const uint32_t *msr_ids, uint64_t *out_vals,
                                          size_t count) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (count > 0 && (!msr_ids || !out_vals))
                    return hv_status::invalid_arg;
                if constexpr (has_cpu_xstate<Backend>) {
                    const auto st = get_xstate_locked(out_xs);
                    if (st != hv_status::ok)
                        return st;
                    for (size_t i = 0; i < count; ++i) {
                        const auto mst = Backend::cpu_get_msr(const_cast<typename Backend::cpu_state &>(_state),
                                                              msr_ids[i], out_vals[i]);
                        if (mst != hv_status::ok)
                            return mst;
                    }
                    return hv_status::ok;
                } else {
                    return hv_status::unsupported;
                }
            }

            hv_status set_xstate_and_msrs(const hv_xstate &in_xs, const uint32_t *msr_ids, const uint64_t *in_vals,
                                          size_t count, bool preserve_xcr0 = false) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if (count > 0 && (!msr_ids || !in_vals))
                    return hv_status::invalid_arg;
                if constexpr (has_cpu_xstate<Backend>) {
                    hv_xstate to_write = in_xs;
                    if (preserve_xcr0) {
                        hv_xstate cur{};
                        const auto gst = get_xstate_locked(cur);
                        if (gst != hv_status::ok)
                            return gst;
                        for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                            cur.fxsave[i] = in_xs.fxsave[i];
                        cur.xstate_bv = in_xs.xstate_bv;
                        to_write = cur;
                    }
                    const auto sst = Backend::cpu_set_xstate(_state, to_write);
                    if (sst != hv_status::ok)
                        return sst;
                    if (!preserve_xcr0 && (to_write.supported_mask & kHvXstateCapXcr0) != 0u)
                        mirror_native_xcr0(to_write.xcr0);
                    for (size_t i = 0; i < count; ++i) {
                        const auto mst = Backend::cpu_set_msr(_state, msr_ids[i], in_vals[i]);
                        if (mst != hv_status::ok)
                            return mst;
                    }
                    return hv_status::ok;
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

            hv_status sync_nested_l2_vmcs_ctx(uint64_t l2_exec_vmcs_pa, const hv_nested_l2_ctx &ctx) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_nested_vmcs_ctx_ops<Backend>)
                    return Backend::cpu_nested_sync_l2_vmcs_ctx(_state, l2_exec_vmcs_pa, ctx);
                else
                    return hv_status::unsupported;
            }

            hv_status get_nested_l2_state(hv_gprs &out_gprs, hv_sregs &out_sregs, uint32_t *out_act = nullptr,
                                          uint32_t *out_intr = nullptr) const noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_nested_vmcs_ctx_ops<Backend>)
                    return Backend::cpu_nested_get_l2_state(_state, out_gprs, out_sregs, out_act, out_intr);
                else
                    return hv_status::unsupported;
            }

            hv_status clear_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized)
                    return hv_status::ok;
                if constexpr (has_cpu_nested_vmcs_clear_op<Backend>)
                    return Backend::cpu_nested_clear_l2_vmcs(_state, l2_exec_vmcs_pa);
                else
                    return hv_status::ok;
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

            hv_status invalidate_nested_ept() noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (has_cpu_nested_ept_ops<Backend>)
                    return Backend::cpu_nested_invalidate_ept(_state);
                else
                    return hv_status::ok;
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

            void on_native_bound(void *native, uint64_t *gpr = nullptr, uint32_t *resume = nullptr) noexcept override {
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

            hv_status run(hv_exit &out_exit) noexcept override {
                return run_impl(out_exit, false, nullptr);
            }

            hv_status run_with_io(hv_exit &out_exit) noexcept override {
                return run_impl(out_exit, true, nullptr);
            }

            hv_status run_with_enter(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept override {
                return run_impl(out_exit, false, enter_override);
            }

            hv_status complete_io(hv_io_id id, hv_io_reply reply) noexcept override {
                uint8_t expected = kStatePending;
                if (!__atomic_compare_exchange_n(&_running, &expected, kStateTransition, false, __ATOMIC_ACQ_REL,
                                                 __ATOMIC_ACQUIRE))
                    return expected == kStateIdle ? hv_status::invalid_arg : hv_status::busy;
                if (quarantined())
                    reply.outcome = hv_io_outcome::fault;
                const auto st = retire_pio(id, reply, backend_pio_ops());
                __atomic_store_n(&_running, io_pending() ? kStatePending : kStateIdle, __ATOMIC_RELEASE);
                return st;
            }

        private:
            hv_status finish_nested_l2(const hv_exit &ex, void *state,
                                       bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
                                       bool (*store)(void *, uint32_t, uint64_t) noexcept,
                                       uint64_t (*current)(const void *) noexcept,
                                       bool (*returned)(void *) noexcept) noexcept override {
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                if constexpr (requires(typename Backend::cpu_state &cpu) {
                                  {
                                      Backend::cpu_finish_nested_l2(cpu, ex, state, peek, store, current, returned)
                                  } noexcept -> std::same_as<hv_status>;
                              }) {
                    return Backend::cpu_finish_nested_l2(_state, ex, state, peek, store, current, returned);
                }
                return hv_status::unsupported;
            }

            [[nodiscard]] pio_ops backend_pio_ops() noexcept {
                using cpu_state = typename Backend::cpu_state;
                pio_ops ops{&_state,
                            [](void *ctx, hv_gprs &regs) noexcept {
                                return Backend::cpu_get_regs(*static_cast<cpu_state *>(ctx), regs);
                            },
                            nullptr};
                if constexpr (has_cpu_scalar_pio_commit<Backend>) {
                    ops.commit = [](void *ctx, const hv_gprs &regs) noexcept {
                        return Backend::cpu_commit_scalar_pio(*static_cast<cpu_state *>(ctx), regs.rip, regs.rax);
                    };
                }
                return ops;
            }

            hv_status run_impl(hv_exit &out_exit, bool report_io, bool (*enter_override)(void *)) noexcept {
                uint8_t expected = kStateIdle;
                if (!__atomic_compare_exchange_n(&_running, &expected, kStateRunning, false, __ATOMIC_ACQ_REL,
                                                 __ATOMIC_ACQUIRE))
                    return hv_status::busy;
                const auto ready = pio_admission();
                if (ready != hv_status::ok) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return ready;
                }
                if (!_initialized || quarantined()) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::invalid_state;
                }
                if (_bound_pcpu < 0) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return hv_status::not_bound;
                }
                bool bp = false;
                auto bp_read = hold_breakpoint_step(&bp);
                if (!bp_read) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    out_exit = {};
                    return hv_status::busy;
                }
                const auto xst = sync_pending_native_xcr0_locked();
                if (xst != hv_status::ok) {
                    __atomic_store_n(&_running, kStateIdle, __ATOMIC_RELEASE);
                    return xst;
                }
                // This flag belongs to the next backend exit, not to the caller's reused envelope.
                out_exit.valid_fields &= ~kHvExitValidScalarPioRegs;
                if (bp)
                    out_exit.translated_data_kind = hv_translated_data_kind::none;
                hv_status st{};
                if constexpr (requires(typename Backend::cpu_state &st_ref, hv_exit &ex_ref, bool (*fn)(void *)) {
                                  { Backend::cpu_run_with_enter(st_ref, ex_ref, fn) } -> std::same_as<hv_status>;
                              }) {
                    st = enter_override ? Backend::cpu_run_with_enter(_state, out_exit, enter_override)
                                        : Backend::cpu_run(_state, out_exit);
                } else {
                    st = Backend::cpu_run(_state, out_exit);
                }
                out_exit.memory_breakpoint = {};
                if (st == hv_status::ok && bp && out_exit.reason == exit_reason::ept_npt_violation &&
                    !nested_l2_active())
                    st = observe_breakpoint(out_exit, bp_read);
                // Publish a ticket before releasing the same lock that guards entry.
                if (st == hv_status::ok && (report_io || owner_domain())) {
                    st = prepare_pio(out_exit, nested_l2_active(), pio_source::typed, backend_pio_ops());
                }
                if (st == hv_status::host_dirty)
                    _quarantined = true;
                __atomic_store_n(&_running, io_pending() ? kStatePending : kStateIdle, __ATOMIC_RELEASE);
                return st;
            }

        public:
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

            hv_status sync_native_xcr0() noexcept override {
                uint64_t pending_xcr0 = 0;
                if (!peek_pending_native_xcr0(pending_xcr0))
                    return hv_status::ok;
                transition_guard guard(&_running);
                if (!guard.locked)
                    return hv_status::busy;
                if (!_initialized || quarantined())
                    return hv_status::invalid_state;
                return sync_pending_native_xcr0_locked();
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
            static constexpr uint8_t kStatePending = 3;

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

            [[nodiscard]] hv_status get_xstate_locked(hv_xstate &out) const noexcept {
                if constexpr (has_cpu_xstate<Backend>) {
                    const auto st = Backend::cpu_get_xstate(const_cast<typename Backend::cpu_state &>(_state), out);
                    if (st != hv_status::ok)
                        return st;
                    uint64_t pending_xcr0 = 0;
                    if ((out.supported_mask & kHvXstateCapXcr0) != 0u && peek_pending_native_xcr0(pending_xcr0)) {
                        if (out.xcr0 != pending_xcr0) {
                            hv_xstate updated = out;
                            updated.xcr0 = pending_xcr0;
                            const auto wst =
                                Backend::cpu_set_xstate(const_cast<typename Backend::cpu_state &>(_state), updated);
                            if (wst != hv_status::ok)
                                return wst;
                            out.xcr0 = pending_xcr0;
                        }
                        const_cast<vp_impl *>(this)->clear_pending_native_xcr0();
                    }
                    return hv_status::ok;
                } else {
                    return hv_status::unsupported;
                }
            }

            [[nodiscard]] hv_status sync_pending_native_xcr0_locked() noexcept {
                if constexpr (has_cpu_xstate<Backend>) {
                    uint64_t pending_xcr0 = 0;
                    if (!peek_pending_native_xcr0(pending_xcr0))
                        return hv_status::ok;
                    hv_xstate xs{};
                    const auto gst = Backend::cpu_get_xstate(_state, xs);
                    if (gst != hv_status::ok)
                        return gst;
                    if ((xs.supported_mask & kHvXstateCapXcr0) == 0u)
                        return hv_status::unsupported;
                    if (xs.xcr0 != pending_xcr0) {
                        xs.xcr0 = pending_xcr0;
                        const auto sst = Backend::cpu_set_xstate(_state, xs);
                        if (sst != hv_status::ok)
                            return sst;
                    }
                    clear_pending_native_xcr0();
                    return hv_status::ok;
                } else {
                    uint64_t pending_xcr0 = 0;
                    return peek_pending_native_xcr0(pending_xcr0) ? hv_status::unsupported : hv_status::ok;
                }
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

namespace syle {

    template <class Backend>
    hv_status hv::init_backend(const host_ops &ops) noexcept {
        if (_ready)
            return hv_status::busy;
        hv_caps probed{};
        const auto st = Backend::probe(probed);
        if (st != hv_status::ok)
            return st;
        const uint64_t epoch = allocate_backend_epoch();
        if (epoch == 0)
            return hv_status::invalid_state;
        probed.vendor = Backend::vendor;
        probed.has_iommu = ops.has_iommu;
        if (ops.smp.pcpu_count)
            probed.max_pcpus = ops.smp.pcpu_count(ops.smp.ctx);

        _host_ops = ops;
        _caps = probed;
        _enable_pcpu = [](uint32_t id, bool &retained) noexcept {
            if constexpr (requires { Backend::enable_pcpu(id, retained); })
                return Backend::enable_pcpu(id, retained);
            else // Backends with atomic acquisition leave no resources on failure.
                return Backend::enable_pcpu(id);
        };
        _disable_pcpu = &Backend::disable_pcpu;
        _cpu_factory = &hv::make_cpu_impl<Backend>;
        _mmu_dispatch = &detail::backend_mmu_dispatch<Backend>;
        _backend_epoch = epoch;
        _ready = true;
        return hv_status::ok;
    }

    template <class Backend>
    hv_status hv::make_cpu_impl(void *storage, uint32_t vcpu_id, uint64_t root_token, bool memory_valid,
                                const host_ops &host) noexcept {
        using Impl = detail::vp_impl<Backend>;
        static_assert(sizeof(Impl) <= detail::kDomainVpBackingBytes, "domain VP backing too small for backend");
        static_assert(alignof(Impl) <= detail::kDomainVpBackingAlign, "domain VP backing alignment insufficient");

        auto *impl = new (storage, detail::placement_tag{}) Impl();
        if (static_cast<const void *>(static_cast<const vp *>(impl)) != storage) {
            impl->~Impl();
            return hv_status::hw_fault;
        }
        const auto st = memory_valid ? impl->init_backend(vcpu_id, root_token, host) : hv_status::invalid_arg;
        if (st != hv_status::ok)
            impl->~Impl();
        return st;
    }

}  // namespace syle

#endif /* SYLE_HV_BACKEND_HV_BACKEND_HPP */
