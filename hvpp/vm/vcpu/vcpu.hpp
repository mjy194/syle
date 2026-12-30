#ifndef SYLE_VM_VCPU_HPP
#define SYLE_VM_VCPU_HPP

#include <cstdint>

#include <hv/hv.hpp>
#include <hv/vp.hpp>
#include "../irq/vlapic.hpp"
#include "../irq/vtimer.hpp"
#include "../plat_conf.h"
#include "../vmem/vmem.hpp"
#include "cpu_model.hpp"

namespace syle {
    class bus;
    class virq;
    class vlapic;
    class vclock;
    class vm;

    enum class cpu_role : uint8_t { bsp, ap };
    enum class exit_act : uint8_t { cont, halt, stop, fault, memory_breakpoint, retry };

    /* One logical vCPU backed directly by a pure C++20 vp instance. */
    class vcpu final {
        public:
            enum class exec_state : uint8_t {
                idle = 0,
                running = 1,
                stopping = 2,
                stopped = 3,
                failed = 4,
            };

            vcpu(uint32_t id, vp &hw, const vmem *memory = nullptr) noexcept
                : _id(id), _hw(&hw), _memory(memory), _role(id ? cpu_role::ap : cpu_role::bsp) {}

            ~vcpu() noexcept = default;
            vcpu(const vcpu &) = delete;
            vcpu &operator=(const vcpu &) = delete;

            [[nodiscard]] bool init(uint32_t id, cpu_role role) noexcept;
            [[nodiscard]] bool rst_init() noexcept;
            [[nodiscard]] bool sipi(uint8_t vec) noexcept;
            void tick_timer(uint64_t now) noexcept;
            [[nodiscard]] uint64_t timer_injections() const noexcept { return _timer_injections; }
            [[nodiscard]] uint64_t timer_injection_failures() const noexcept { return _timer_injection_failures; }
            [[nodiscard]] uint64_t ipi_injections() const noexcept { return _ipi_injections; }
            [[nodiscard]] uint64_t ipi_injection_failures() const noexcept { return _ipi_injection_failures; }

            [[nodiscard]] hv_status run_typed(uint32_t pcpu_id, hv_exit &out_exit) noexcept;
            [[nodiscard]] exit_act step_once(uint32_t pcpu_id, uint64_t now_ns, bus &dev_bus, virq &irq_ctrl,
                                             hv_exit &out_exit) noexcept;
            void request_stop() noexcept;
            [[nodiscard]] bool stopped() const noexcept {
                return load_state() == exec_state::stopped && (!_hw || !_hw->io_pending());
            }
            [[nodiscard]] bool quiescent() const noexcept {
                const auto st = load_state();
                return (st == exec_state::idle || st == exec_state::stopped) && (!_hw || !_hw->io_pending());
            }
            [[nodiscard]] bool resume() noexcept {
                if (_hw && _hw->io_pending())
                    return false;
                uint8_t expected = static_cast<uint8_t>(exec_state::stopped);
                if (__atomic_compare_exchange_n(&_exec_state, &expected, static_cast<uint8_t>(exec_state::idle),
                                                false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    return true;
                return expected == static_cast<uint8_t>(exec_state::idle);
            }

            [[nodiscard]] uint32_t id() const noexcept { return _id; }
            [[nodiscard]] cpu_role role() const noexcept { return _role; }
            [[nodiscard]] bool halted() const noexcept { return _halted || _wait_sipi; }
            [[nodiscard]] bool waiting_sipi() const noexcept { return _wait_sipi; }
            [[nodiscard]] vp *hw() noexcept { return _hw; }
            [[nodiscard]] const vp *hw() const noexcept { return _hw; }
            [[nodiscard]] const vmem *memory() const noexcept { return _memory; }

            [[nodiscard]] cpu_model &model() noexcept { return _model; }
            [[nodiscard]] const cpu_model &model() const noexcept { return _model; }

            [[nodiscard]] bool bind_vlapic(vlapic *apic) noexcept {
                const auto s = load_state();
                if (!_hw || (s != exec_state::idle && s != exec_state::stopped))
                    return false;
                _vlapic = apic;
                return true;
            }

            [[nodiscard]] vlapic *apic() noexcept { return _vlapic; }
            [[nodiscard]] const vlapic *apic() const noexcept { return _vlapic; }
            struct ipi_sink {
                    void *ctx{};
                    bool (*send)(void *ctx, const vcpu &source, uint32_t dest_id,
                                 hv_ipi_mode mode, uint8_t vector) noexcept {};
            };

            struct nested_sink {
                    void *ctx{};
                    exit_act (*handle_exit)(void *ctx, vcpu &vc, const hv_exit &ex) noexcept {};
                    // Backend-only bindings supply this after attaching nested execution.
                    bool (*read_msr)(void *ctx, uint32_t msr, uint64_t &val) noexcept {};
            };

            struct write_span {
                    uint8_t *ptr[2]{};
                    size_t len[2]{};
                    size_t count{};
            };

            struct guest_mem_sink {
                    void *ctx{};
                    bool (*read_gva)(void *ctx, uint64_t gva, void *out, size_t len,
                                     const hv_sregs &sregs) noexcept {};
                    bool (*write_gva)(void *ctx, uint64_t gva, const void *in, size_t len,
                                      const hv_sregs &sregs) noexcept {};
                    bool (*prepare_write_gva)(void *ctx, uint64_t gva, size_t len,
                                              const hv_sregs &sregs, write_span &out) noexcept {};
            };

            void bind_ipi_sink(ipi_sink sink) noexcept { _ipi = sink; }
            void set_logical_count(uint8_t count) noexcept { _logical_count = count ? count : 1u; }
            void bind_nested_sink(nested_sink sink) noexcept { _nested = sink; }
            void bind_guest_mem_sink(guest_mem_sink sink) noexcept { _guest_mem = sink; }
            void clear_host_ops() noexcept {
                _guest_mem = {};
                _tsc_khz = UINT64_C(2000000);
                _tsc_origin = 0u;
                _clock_offset_ns = 0u;
            }
            void reset_timer() noexcept {
                _timer.reset();
                _tsc_deadline = 0u;
            }
            [[nodiscard]] bool nested_backed() const noexcept { return _nested.handle_exit || _nested.read_msr; }
            void set_tsc_khz(uint64_t khz) noexcept { _tsc_khz = (khz >= 1000u) ? khz : UINT64_C(2000000); }
            [[nodiscard]] uint64_t tsc_khz() const noexcept { return _tsc_khz; }
            void set_tsc_origin(uint64_t origin) noexcept { _tsc_origin = origin; }
            void set_clock_offset_ns(uint64_t offset_ns) noexcept { _clock_offset_ns = offset_ns; }
            void set_platform_config(const vm_devices::plat_conf &cfg) noexcept { _lapic_base = cfg.lapic_base; }
            void set_lapic_base(uint64_t base) noexcept { _lapic_base = base; }
            [[nodiscard]] uint64_t lapic_base() const noexcept { return _lapic_base; }
            void mark_faulted() noexcept {
                _faulted = true;
                request_stop();
            }
            [[nodiscard]] bool faulted() const noexcept { return _faulted; }

            [[nodiscard]] vtimer &timer() noexcept { return _timer; }
            [[nodiscard]] const vtimer &timer() const noexcept { return _timer; }

            struct step_hooks {
                    void *ctx{};
                    void (*before_hw_run)(void *ctx) noexcept {};
                    void (*after_hw_run)(void *ctx) noexcept {};
            };

        private:
            friend class vm;
            [[nodiscard]] exit_act step_on(uint32_t pcpu_id, uint64_t now_ns, bus &dev_bus,
                                           virq &irq_ctrl, hv_exit &out_exit, domain *domain, vclock *clock,
                                           const step_hooks *hooks = nullptr) noexcept;
            [[nodiscard]] bool deliver_ipi(hv_ipi_mode mode, uint8_t vector, bool deferred) noexcept;
            class execution;
            [[nodiscard]] exec_state load_state() const noexcept {
                return static_cast<exec_state>(__atomic_load_n(&_exec_state, __ATOMIC_ACQUIRE));
            }

            uint32_t _id{};
            uint8_t _logical_count{1};
            vp *_hw{};
            const vmem *_memory{};
            vlapic *_vlapic{};
            cpu_role _role{cpu_role::bsp};
            bool _halted{};
            bool _wait_sipi{};
            uint8_t _sipi_vec{};
            // Encode valid separately so a SIPI to vector zero is representable.
            uint16_t _pending_startup{};
            [[nodiscard]] bool startup_pending() const noexcept {
                return __atomic_load_n(&_pending_startup, __ATOMIC_ACQUIRE) != 0;
            }
            uint8_t _exec_state{static_cast<uint8_t>(exec_state::idle)};
            uint64_t _lapic_base{vm_devices::plat_conf{}.lapic_base};
            cpu_model _model{};
            vtimer _timer{};
            ipi_sink _ipi{};
            nested_sink _nested{};
            guest_mem_sink _guest_mem{};
            uint64_t _tsc_khz{UINT64_C(2000000)};
            uint64_t _tsc_origin{};
            uint64_t _clock_offset_ns{};
            uint64_t _timer_injections{};
            uint64_t _timer_injection_failures{};
            uint64_t _ipi_injections{};
            uint64_t _ipi_injection_failures{};
            uint64_t _tsc_deadline{};
            uint64_t _msr_apic_base{};
            uint64_t _msr_tsc_adjust{};
            uint64_t _msr_mtrr_def_type{};
            uint64_t _msr_mtrr_var[16]{};
            uint64_t _msr_mtrr_fix[11]{};
            uint64_t _msr_mcg_status{};
            uint64_t _msr_mc_ctl[4]{};
            bool _faulted{};
    };

}  // namespace syle

#endif
