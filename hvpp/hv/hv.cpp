#include <hv/hv.hpp>
#include <hv/hvcpu.hpp>

#include <new>
#include <type_traits>
#include "backend/hv_backend.hpp"
#include "backend/l2_config.hpp"

namespace syle {

    const detail::mmu_dispatch &hv::mmu_dispatch() const noexcept {
        static constinit const detail::mmu_dispatch empty{};
        return _mmu_dispatch ? *_mmu_dispatch : empty;
    }

    /* Concrete backends serialize prepare and complete with entry, state
     * mutation and teardown. Synthetic CPUs use the same contract serially.
     * A device may have acted already: an ambiguous failure is terminal. */
    class hvcpu::pio_retirement final {
        public:
            [[nodiscard]] bool pending() const noexcept {
                return __atomic_load_n(&_phase, __ATOMIC_ACQUIRE) == waiting;
            }

            [[nodiscard]] hv_status admission() const noexcept {
                const auto phase = __atomic_load_n(&_phase, __ATOMIC_ACQUIRE);
                return phase == idle ? hv_status::ok : phase == waiting ? hv_status::busy : hv_status::invalid_state;
            }

            hv_status prepare_typed(hv_exit &ex, bool nested, const pio_ops &ops) noexcept {
                ex.io = {};
                if (nested || ex.reason != exit_reason::io)
                    return hv_status::ok;
                if (!(ex.valid_fields & kHvExitValidQual))
                    return hv_status::hw_fault;
                if (ex.qual & 16u) // Verified string exit: keep the legacy path.
                    return hv_status::ok;
                constexpr uint32_t needed = kHvExitValidInsnLen | kHvExitValidScalarPioRegs;
                if ((ex.valid_fields & needed) != needed)
                    return hv_status::hw_fault; // No ticket, fallback or device submission.
                if (!ops.commit)
                    return hv_status::unsupported;
                return prepare(ex, false, ops);
            }

            // Standalone synthetic/legacy implementations supply their own
            // coherent register view; typed hardware must use prepare_typed.
            hv_status prepare(hv_exit &ex, bool nested, const pio_ops &ops) noexcept {
                ex.io = {};
                // Only scalar port instructions in the ordinary path. Leave MMIO,
                // string I/O and nested exits byte-for-byte in their legacy form.
                if (nested || ex.reason != exit_reason::io || (ex.qual & 16u))
                    return hv_status::ok;
                if (!ex.insn_len || ex.insn_len > 15u)
                    return hv_status::invalid_arg;
                const uint8_t width = static_cast<uint8_t>((ex.qual & 7u) + 1u);
                if (width != 1u && width != 2u && width != 4u)
                    return hv_status::invalid_arg;
                const auto port = static_cast<uint16_t>(ex.qual >> 16);
                const bool write = (ex.qual & 8u) == 0u;
                hv_gprs regs{};
                const auto st = ops.read(ops.ctx, regs);
                if (st != hv_status::ok)
                    return st;
                // Match the existing bus path: reject before opening a
                // device transaction if the saved RIP cannot advance.
                if (regs.rip > UINT64_MAX - ex.insn_len)
                    return hv_status::invalid_arg;
                if (!_id.cpu)
                    _id.cpu = allocate_cookie();
                if (!_id.cpu || _id.sequence == UINT64_MAX)
                    return hv_status::invalid_state;
                ++_id.sequence;
                _rip = regs.rip;
                _length = static_cast<uint8_t>(ex.insn_len);
                _input_width = write ? 0u : width;
                ex.io = {_id, hv_io_kind::pio, write, width, port, regs.rax};
                __atomic_store_n(&_phase, waiting, __ATOMIC_RELEASE);
                return hv_status::ok;
            }

            hv_status complete(hv_io_id id, hv_io_reply reply, const pio_ops &ops) noexcept {
                if (!pending() || !(id == _id))
                    return hv_status::invalid_arg;
                if (reply.outcome == hv_io_outcome::rejected) {
                    // Only legal when the caller can prove there was no device effect.
                    __atomic_store_n(&_phase, idle, __ATOMIC_RELEASE);
                    return hv_status::ok;
                }
                hv_status st = hv_status::hw_fault;
                if (reply.outcome == hv_io_outcome::ok) {
                    hv_gprs regs{};
                    st = ops.read(ops.ctx, regs);
                    if (st == hv_status::ok && regs.rip != _rip)
                        st = hv_status::invalid_state;
                    if (st == hv_status::ok) {
                        if (_input_width) {
                            const uint64_t mask = value_mask(_input_width);
                            const uint64_t val = reply.value & mask;
                            regs.rax = _input_width == 4u ? val : (regs.rax & ~mask) | val;
                        }
                        regs.rip += _length;
                        st = ops.commit ? ops.commit(ops.ctx, regs) : hv_status::unsupported;
                    }
                }
                __atomic_store_n(&_phase, st == hv_status::ok ? idle : failed, __ATOMIC_RELEASE);
                return st;
            }

        private:
            static uint64_t value_mask(uint8_t width) noexcept {
                return UINT64_MAX >> (64u - 8u * width);
            }

            // Only the first scalar access per CPU lifetime contends on this counter.
            static uint64_t allocate_cookie() noexcept {
                uint64_t current = __atomic_load_n(&_last_cookie, __ATOMIC_RELAXED);
                while (current != UINT64_MAX) {
                    if (__atomic_compare_exchange_n(&_last_cookie, &current, current + 1u, false,
                                                   __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                        return current + 1u;
                }
                return 0u;
            }

            static inline constinit uint64_t _last_cookie{};
            static constexpr uint8_t idle = 0u, waiting = 1u, failed = 2u;
            hv_io_id _id{};
            uint64_t _rip{};
            uint8_t _length{}, _input_width{}, _phase{};
    };

    hvcpu::pio_ops hvcpu::serial_pio_ops() noexcept {
        return {this,
                [](void *ctx, hv_gprs &regs) noexcept { return static_cast<hvcpu *>(ctx)->get_regs(regs); },
                [](void *ctx, const hv_gprs &regs) noexcept { return static_cast<hvcpu *>(ctx)->set_regs(regs); }};
    }

    hv_status hvcpu::bind_for_run(uint32_t pcpu_id) noexcept {
        const auto st = bind_pcpu(pcpu_id);
        if (st != hv_status::ok)
            return st;
        if (!pcpu_pinned()) {
            const auto pin_st = pin_pcpu(true);
            if (pin_st != hv_status::ok && pin_st != hv_status::unsupported)
                return pin_st;
        }
        return hv_status::ok;
    }

    hv_status hvcpu::run_on(uint32_t pcpu_id, hv_exit &out) noexcept {
        const auto st = bind_for_run(pcpu_id);
        return st == hv_status::ok ? run_with_io(out) : st;
    }

    hv_status hvcpu::install_startup_vector(uint8_t vector, bool &rollback_failed) noexcept {
        rollback_failed = false;
        if (has_typed_backend() && bound_pcpu() >= 0 && !on_bound_pcpu())
            return hv_status::not_bound;
        hv_sregs original_sregs{};
        hv_gprs original_gprs{};
        if (const auto st = get_sregs(original_sregs); st != hv_status::ok)
            return st;
        if (const auto st = get_regs(original_gprs); st != hv_status::ok)
            return st;
        hv_sregs next_sregs{};
        next_sregs.cs = {static_cast<uint64_t>(vector) << 12, 0xffffu,
                         static_cast<uint16_t>(static_cast<uint32_t>(vector) << 8), 0x009bu};
        next_sregs.ds = {0u, 0xffffu, 0u, 0x0093u};
        next_sregs.es = {0u, 0xffffu, 0u, 0x0093u};
        next_sregs.fs = {0u, 0xffffu, 0u, 0x0093u};
        next_sregs.gs = {0u, 0xffffu, 0u, 0x0093u};
        next_sregs.ss = {0u, 0xffffu, 0u, 0x0093u};
        /* Intel SDM Vol. 3A Table 9-1 & Vol. 3C §26.3.1.2: TR must be a usable busy TSS (0x8b);
         * LDTR may be marked unusable (0x10000). */
        next_sregs.tr = {0u, 0xffffu, 0u, 0x008bu};
        next_sregs.ldtr = {0u, 0xffffu, 0u, 0x10000u};
        next_sregs.gdt_limit = 0xffffu;
        next_sregs.idt_limit = 0xffffu;
        next_sregs.cr0 = UINT64_C(0x60000010);
        next_sregs.cr4 = 0u;
        next_sregs.dr7 = UINT64_C(0x00000400);
        auto next_gprs = original_gprs;
        next_gprs.rip = 0;
        next_gprs.rflags = UINT64_C(0x2);
        if (const auto st = set_sregs(next_sregs); st != hv_status::ok)
            return st;
        const auto st = set_regs(next_gprs);
        if (st != hv_status::ok)
            rollback_failed = set_sregs(original_sregs) != hv_status::ok;
        return st;
    }

    hv_status hvcpu::run_with_io(hv_exit &out) noexcept {
        const auto ready = pio_admission();
        if (ready != hv_status::ok)
            return ready;
        const auto st = run(out);
        if (st != hv_status::ok)
            return st;
        return prepare_pio(out, nested_l2_active(), pio_source::serial, serial_pio_ops());
    }

    hv_status hvcpu::complete_io(hv_io_id id, hv_io_reply reply) noexcept {
        return retire_pio(id, reply, serial_pio_ops());
    }

    hv_status hvcpu::pio_admission() const noexcept { return io_state().admission(); }

    hv_status hvcpu::prepare_pio(hv_exit &out, bool nested, pio_source source, const pio_ops &ops) noexcept {
        return source == pio_source::typed ? io_state().prepare_typed(out, nested, ops)
                                           : io_state().prepare(out, nested, ops);
    }

    hv_status hvcpu::retire_pio(hv_io_id id, hv_io_reply reply, const pio_ops &ops) noexcept {
        return io_state().complete(id, reply, ops);
    }

    bool hvcpu::io_pending() const noexcept { return io_state().pending(); }

    hvcpu::hvcpu() noexcept {
        static_assert(sizeof(pio_retirement) <= sizeof(_io_storage) && alignof(pio_retirement) <= 8);
        static_assert(std::is_trivially_destructible_v<pio_retirement>);
        ::new (_io_storage) pio_retirement{};
    }

    hvcpu::pio_retirement &hvcpu::io_state() noexcept {
        return *__builtin_launder(reinterpret_cast<pio_retirement *>(_io_storage));
    }

    const hvcpu::pio_retirement &hvcpu::io_state() const noexcept {
        return *__builtin_launder(reinterpret_cast<const pio_retirement *>(_io_storage));
    }

    detail::nested_l2_register_view detail::nested_l2_registers(const hv_nested_l2_config &cfg) noexcept {
        return {cfg.gprs, cfg.sregs};
    }

    hv_status hvcpu::sync_nested_l2_vmcs(uint64_t l2_exec_vmcs_pa, const hv_gprs &gprs,
                                         const hv_sregs &sregs) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        cfg.cr0_read_shadow = sregs.cr0;
        cfg.cr4_read_shadow = sregs.cr4;
        return sync_nested_l2_vmcs_config(l2_exec_vmcs_pa, cfg);
    }

    namespace {
        constinit uint64_t next_hv_backend_epoch = 0;
    }  // namespace

    hv::~hv() noexcept {
        if (_resources_owned || _service_registered || _active_mems != 0)
            __builtin_trap();
    }

    uint64_t hv::allocate_backend_epoch() noexcept {
        uint64_t current = __atomic_load_n(&next_hv_backend_epoch, __ATOMIC_RELAXED);
        for (;;) {
            if (current == UINT64_MAX)
                return 0u;
            const uint64_t next = current + 1u;
            if (__atomic_compare_exchange_n(&next_hv_backend_epoch, &current, next, false, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED)) {
                return next;
            }
        }
    }

    int64_t hv::acquire() noexcept {
        if (!_resources.acquire)
            return 0;
        /* A callback can acquire partially before reporting failure. Ownership is
         * recorded first and remains set until an explicit release succeeds. */
        _resources_owned = true;
        return _resources.acquire(_resource_context) ? -SYLE_HV_EQUARANTINED : 0;
    }

    int64_t hv::release() noexcept {
        if (_service_registered && _service.drain(_service_context))
            return -SYLE_HV_EQUARANTINED;
        if (_resources_owned) {
            if (_resources.release(_resource_context))
                return -SYLE_HV_EQUARANTINED;
            _resources_owned = false;
        }
        return 0;
    }

    bool hv::accepts_service(const hv_instance_service *service, void *context) const noexcept {
        return service && service->drain &&
               (!_service_registered || (_service.drain == service->drain && _service_context == context));
    }

    bool hv::register_service(const hv_instance_service *service, void *context) noexcept {
        if (!accepts_service(service, context))
            return false;
        if (_service_registered)
            return true;
        _service = *service;
        _service_context = context;
        _service_registered = true;
        return true;
    }

    void hv::reset() noexcept {
        _resources = {};
        _resource_context = nullptr;
        _service = {};
        _service_context = nullptr;
        _service_registered = false;
        _iommu = nullptr;
        _ready = false;
        _enable_pcpu = nullptr;
        _disable_pcpu = nullptr;
        _cpu_factory = nullptr;
        _mmu_dispatch = {};
        _caps = {};
        _host_ops = {};
    }

}  // namespace syle
