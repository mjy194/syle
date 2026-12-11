#ifndef SYLE_HV_DETAIL_BACKEND_HPP
#define SYLE_HV_DETAIL_BACKEND_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>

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

    /* Internal Stage-2 MMU dispatch table owned by value per hv and hvmem instance. */
    struct mmu_dispatch {
            hv_status (*init)(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                              uint64_t &root_token) noexcept {};
            hv_status (*destroy)(uint64_t root_pa) noexcept {};
            hv_status (*map)(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*unmap)(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {};
            hv_status (*protect)(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {};
            hv_status (*flush)(uint16_t space_id, uint64_t root_token) noexcept {};
    };

    template <hv_backend Backend>
    constexpr mmu_dispatch make_mmu_dispatch() noexcept {
        return {
            &Backend::mmu_init,
            &Backend::mmu_destroy,
            &Backend::mmu_map,
            &Backend::mmu_unmap,
            &Backend::mmu_protect,
            &Backend::mmu_flush,
        };
    }

    /* Single shared template implementation of hvcpu state machine over any hv_backend. */
    template <hv_backend Backend>
    class hvcpu_impl final : public hvcpu {
        public:
            hvcpu_impl() noexcept : hvcpu(nullptr) {}

            [[nodiscard]] hv_status init_backend(uint32_t id, const hvmem &mem) noexcept {
                if (!mem.valid())
                    return hv_status::invalid_arg;
                _vcpu_id = id;
                const auto st = Backend::cpu_init(_state, id, mem.root_token());
                if (st != hv_status::ok)
                    return st;
                _initialized = true;
                return hv_status::ok;
            }

            hv_status bind_pcpu(uint32_t pcpu_id) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                if (_bound_pcpu == static_cast<int32_t>(pcpu_id))
                    return hv_status::ok;
                if (_bound_pcpu >= 0) {
                    const auto ust = Backend::cpu_unbind(_state);
                    if (ust != hv_status::ok) {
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
                }
                return st;
            }

            hv_status unbind_pcpu() noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                if (_bound_pcpu < 0)
                    return hv_status::ok;
                const auto st = Backend::cpu_unbind(_state);
                if (st != hv_status::ok) {
                    _quarantined = true;
                    return st;
                }
                _bound_pcpu = -1;
                return hv_status::ok;
            }

            hv_status get_regs(hv_gprs &out) const noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_get_regs(const_cast<typename Backend::cpu_state &>(_state), out);
            }

            hv_status set_regs(const hv_gprs &in) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_set_regs(_state, in);
            }

            hv_status get_sregs(hv_sregs &out) const noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_get_sregs(const_cast<typename Backend::cpu_state &>(_state), out);
            }

            hv_status set_sregs(const hv_sregs &in) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_set_sregs(_state, in);
            }

            hv_status get_msr(uint32_t msr, uint64_t &val) const noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_get_msr(const_cast<typename Backend::cpu_state &>(_state), msr, val);
            }

            hv_status set_msr(uint32_t msr, uint64_t val) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_set_msr(_state, msr, val);
            }

            hv_status set_controls(const hv_cpu_controls &ctrl) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_set_controls(_state, ctrl);
            }

            hv_status inject_event(const hv_event &ev) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_inject_event(_state, ev);
            }

            hv_status request_irq_window(bool enable) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                return Backend::cpu_request_irq_window(_state, enable);
            }

            hv_status run(hv_exit &out_exit) noexcept override {
                if (!_initialized || _quarantined)
                    return hv_status::invalid_state;
                if (_bound_pcpu < 0)
                    return hv_status::not_bound;
                return Backend::cpu_run(_state, out_exit);
            }

            uint32_t vcpu_id() const noexcept override {
                return _vcpu_id;
            }

            int32_t bound_pcpu() const noexcept override {
                return _bound_pcpu;
            }

            hv_vendor backend_vendor() const noexcept override {
                return Backend::vendor;
            }

            bool quarantined() const noexcept override {
                return _quarantined;
            }

            typename Backend::cpu_state &state() noexcept {
                return _state;
            }

        private:
            hv_status destroy() noexcept override {
                if (!_initialized)
                    return hv_status::ok;
                if (_bound_pcpu >= 0) {
                    const auto ust = Backend::cpu_unbind(_state);
                    if (ust != hv_status::ok) {
                        // Failed unbind may have left hardware state partially torn down:
                        // quarantine this vCPU so only destroy() retry is permitted.
                        _quarantined = true;
                        return ust;
                    }
                    _bound_pcpu = -1;
                }
                const auto dst = Backend::cpu_destroy(_state);
                if (dst != hv_status::ok) {
                    _quarantined = true;
                    return dst;
                }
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
    };

}  // namespace syle::detail

#endif /* SYLE_HV_DETAIL_BACKEND_HPP */
