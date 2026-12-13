#ifndef SYLE_VM_VCPU_LEGACY_BANK_HPP
#define SYLE_VM_VCPU_LEGACY_BANK_HPP

#include "../../hv/abi/arch_state.h"
#include "../../hv/abi/cpu_abi.h"
#include "../../hv/abi/cpu_exit.h"
#include "../../hv/abi/msr_list.h"
#include "../../hv/hvcpu.hpp"
#include "ext/debug.h"

namespace syle {
    class vcpu;
}

namespace syle::detail {

    inline constexpr uint32_t kLegacyMsrIds[LVS_MSR_COUNT] = {
        0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
    };

    inline cpu_control_result commit_cpu_controls(cpu_control_state &state, const cpu_vmcs_io &io,
                                                  const cpu_control_state &next,
                                                  const cpu_fixed_bits &caps) noexcept {
        if (!io.read || !io.write)
            return CPU_CONTROL_REJECTED;
        // Copy inputs before invoking callbacks; current and next may alias.
        const auto wanted = next;
        const uint64_t cr0 = wanted.cr0 | (caps.cr0_fixed0 & ~UINT64_C(0x80000001));
        const uint64_t cr4 = wanted.cr4 | UINT64_C(0x2000);
        uint64_t entry;
        if ((cr0 & ~caps.cr0_fixed1) || (cr4 & caps.cr4_fixed0) != caps.cr4_fixed0 || (cr4 & ~caps.cr4_fixed1) ||
            !io.read(io.context, 0x4012, &entry))
            return CPU_CONTROL_REJECTED;
        entry = (entry & ~UINT64_C(0x200)) | (wanted.ia32e ? 0x200 : 0);
        const uint32_t fields[] = {0x6800, 0x6004, 0x6802, 0x6804, 0x6006, 0x2806, 0x4012};
        const uint64_t values[] = {cr0, wanted.cr0, wanted.cr3, cr4, wanted.cr4, wanted.efer, entry};
        for (unsigned i = 0; i < 7; ++i)
            if (!io.write(io.context, fields[i], values[i]))
                return CPU_CONTROL_PARTIAL;
        state = wanted;
        return CPU_CONTROL_COMMITTED;
    }

    // Legacy C-bank execution and register-bank adapter (retired out of hv/hvcpu.{hpp,cpp}
    // into vm/vcpu/ in Phase D2). Delegates extended state / MSR / XCR0 to hvcpu's pure
    // unified interface whenever a typed hvcpu backend is attached.
    class legacy_cpu_bank final {
        public:
            using executor = lvs_result (*)(void *, lvs_state *, const lvs_ops *);

            explicit legacy_cpu_bank(lvs_state *data) noexcept : _data(data) {}
            ~legacy_cpu_bank() noexcept = default;

            legacy_cpu_bank(const legacy_cpu_bank &) = delete;
            legacy_cpu_bank &operator=(const legacy_cpu_bank &) = delete;
            legacy_cpu_bank(legacy_cpu_bank &&) = delete;
            legacy_cpu_bank &operator=(legacy_cpu_bank &&) = delete;

            [[nodiscard]] bool quarantined() const noexcept {
                return _typed && _typed->quarantined();
            }

            [[nodiscard]] bool has_typed_backend() const noexcept {
                return _typed && _typed->has_typed_backend();
            }

            bool bind_native(lvn_context *native, fbd_bank *debug) noexcept {
                if (!_data || !native || !debug || (_native && (_native != native || _debug != debug)))
                    return false;
                _native = native;
                _debug = debug;
                if (_typed) {
                    uint64_t *gpr = nullptr;
                    uint32_t *resume = nullptr;
                    syle_lvn_native_ptrs(native, &gpr, &resume);
                    _typed->on_native_bound(native, gpr, resume);
                    _typed->bind_native_xcr0(native, &native_xcr0_ops());
                }
                return true;
            }

            bool bind_architecture(const cpu_arch_backend &backend) noexcept {
                if (!_data || !_native || !backend.vmcs.read || !backend.vmcs.write || !backend.identity ||
                    !backend.controls)
                    return false;
                if (_architecture.identity) {
                    const auto &a = _architecture;
                    const auto &b = backend;
                    return a.vmcs.context == b.vmcs.context && a.vmcs.read == b.vmcs.read &&
                           a.vmcs.write == b.vmcs.write && a.identity == b.identity && a.controls == b.controls &&
                           a.fixed.cr0_fixed0 == b.fixed.cr0_fixed0 && a.fixed.cr0_fixed1 == b.fixed.cr0_fixed1 &&
                           a.fixed.cr4_fixed0 == b.fixed.cr4_fixed0 && a.fixed.cr4_fixed1 == b.fixed.cr4_fixed1;
                }
                _architecture = backend;
                return true;
            }

            [[nodiscard]] uint64_t state_identity() const noexcept {
                if (!_data || !_data->ready || !_data->guest_valid || _data->host_dirty || quarantined())
                    return 0;
                // Software-only test/probe CPUs have no VMCS. Their bank is the identity.
                return _architecture.identity ? _architecture.identity(_architecture.vmcs.context)
                                              : reinterpret_cast<uintptr_t>(_data);
            }

            bool read_register(cpu_register reg, uint64_t &out) const noexcept {
                if (!state_identity())
                    return false;
                if (reg >= CPU_DR0 && reg <= CPU_DR3) {
                    if (!_debug)
                        return false;
                    out = _debug->address[reg - CPU_DR0];
                    return true;
                }
                if (reg == CPU_XCR0) {
                    if (!_native || !syle_lvn_has_osxsave(_native))
                        return false;
                    if (has_typed_backend()) {
                        hv_xstate xs{};
                        if (_typed->get_xstate(xs) != hv_status::ok || (xs.supported_mask & kHvXstateCapXcr0) == 0u)
                            return false;
                        out = xs.xcr0;
                        return true;
                    }
                    return syle_lvn_read_reg(_native, reg, &out);
                }
                if ((reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) || reg == CPU_CR2 || reg == CPU_DR6 ||
                    (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING)) {
                    return _native && syle_lvn_read_reg(_native, reg, &out);
                }
                if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
                    if (has_typed_backend())
                        return _typed->get_msr(kLegacyMsrIds[reg - CPU_STAR], out) == hv_status::ok;
                    out = _data->guest.msr[reg - CPU_STAR];
                    return true;
                }
                const auto field = guest_field(reg);
                return field != UINT32_MAX && _architecture.vmcs.read &&
                       _architecture.vmcs.read(_architecture.vmcs.context, field, &out);
            }

            bool write_register(cpu_register reg, uint64_t value) noexcept {
                if (!state_identity())
                    return false;
                if (reg >= CPU_DR0 && reg <= CPU_DR3) {
                    if (!_debug)
                        return false;
                    _debug->address[reg - CPU_DR0] = value;
                    return true;
                }
                if (reg == CPU_XCR0) {
                    if (!_native || !syle_lvn_has_osxsave(_native))
                        return false;
                    if (has_typed_backend())
                        return _typed->set_xcr0(value) == hv_status::ok;
                    return syle_lvn_write_reg(_native, reg, value);
                }
                if ((reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) || reg == CPU_CR2 || reg == CPU_DR6 ||
                    (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING)) {
                    return _native && syle_lvn_write_reg(_native, reg, value);
                }
                if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
                    if (has_typed_backend()) {
                        if (_typed->set_msr(kLegacyMsrIds[reg - CPU_STAR], value) != hv_status::ok)
                            return false;
                    }
                    _data->guest.msr[reg - CPU_STAR] = value;
                    return true;
                }
                // Control registers must be committed as one coherent mode transition.
                if (reg == CPU_CR0 || reg == CPU_CR3 || reg == CPU_CR4 || reg == CPU_EFER)
                    return false;
                const auto field = guest_field(reg);
                return field != UINT32_MAX && _architecture.vmcs.write &&
                       _architecture.vmcs.write(_architecture.vmcs.context, field, value);
            }

            bool write_controls(const cpu_control_state &state) noexcept {
                if (!state_identity() || !_architecture.controls)
                    return false;
                return commit_cpu_controls(*_architecture.controls, _architecture.vmcs, state, _architecture.fixed) ==
                       CPU_CONTROL_COMMITTED;
            }

            void invalidate_exit() noexcept {
                if (_native)
                    syle_lvn_invalidate_exit(_native);
            }

            bool read_exit(cpu_exit_snapshot &out) const noexcept {
                if (!_native || !_data || _data->host_dirty || quarantined())
                    return false;
                return syle_lvn_read_exit(_native, &out);
            }

            bool read_extended(lvs_image &image) const noexcept {
                if (!state_identity())
                    return false;
                if (has_typed_backend()) {
                    hv_xstate xs{};
                    uint64_t msrs[LVS_MSR_COUNT]{};
                    if (_typed->get_xstate_and_msrs(xs, kLegacyMsrIds, msrs, LVS_MSR_COUNT) != hv_status::ok)
                        return false;
                    for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                        image.fx[i] = xs.fxsave[i];
                    for (size_t i = 0; i < 8u; ++i)
                        image.fx[512u + i] = static_cast<uint8_t>((xs.xstate_bv >> (i * 8u)) & 0xffu);
                    for (size_t i = 520u; i < sizeof(image.fx); ++i)
                        image.fx[i] = 0u;
                    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                        image.msr[i] = msrs[i];
                    return true;
                }
                image = _data->guest;
                return true;
            }

            bool write_extended(const lvs_image &image) noexcept {
                if (!state_identity())
                    return false;
                if (has_typed_backend()) {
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
                    for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                        xs.fxsave[i] = image.fx[i];
                    xs.xstate_bv = bv;
                    if (_typed->set_xstate_and_msrs(xs, kLegacyMsrIds, image.msr, LVS_MSR_COUNT, true) !=
                        hv_status::ok)
                        return false;
                }
                _data->guest = image;
                return true;
            }

            [[nodiscard]] bool init() noexcept {
                if (!aligned() || _data->ready || _data->host_dirty)
                    return false;
                for (unsigned i = 0; i < sizeof _data->guest.fx; ++i)
                    _data->guest.fx[i] = 0;
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    _data->guest.msr[i] = 0;
                _data->guest.fx[0] = 0x7f;
                _data->guest.fx[1] = 3;
                _data->guest.fx[24] = 0x80;
                _data->guest.fx[25] = 0x1f;
                _data->ready = true;
                _data->guest_valid = true;
                return true;
            }

            [[nodiscard]] bool restore_host(const lvs_ops *ops) noexcept {
                if (!aligned() || !valid_ops(ops) || !_data->ready)
                    return false;
                if (!_data->host_dirty)
                    return true;
                if (!same_ops(_data->owner, *ops))
                    return false;
                bool ok = true;
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    if (!ops->write_msr(ops->ctx, kLegacyMsrIds[i], _data->host.msr[i]))
                        ok = false;
                if (!ops->load_fx(ops->ctx, _data->host.fx))
                    ok = false;
                if (ok)
                    _data->host_dirty = false;
                return ok;
            }

            [[nodiscard]] lvs_result run(const lvs_ops *ops) noexcept {
                if (!aligned() || !valid_ops(ops) || !_data->ready || !_data->guest_valid || _data->host_dirty ||
                    quarantined())
                    return LVS_BAD_STATE;
                // Backend callbacks/context are copied before any callback can mutate the
                // supplied ops object. The retained bank owns the same snapshot on retry.
                const lvs_ops req = *ops;
                if (!capture_image(_data->host, req))
                    return LVS_CAPTURE_FAILED;
                host_scope restore(*this, req);
                return restore.finish(enter(req));
            }

            [[nodiscard]] lvs_result run_with(const lvs_ops *ops, executor execute, void *context) noexcept {
                if (!_data || quarantined())
                    return LVS_BAD_STATE;
                return execute ? execute(context, _data, ops) : run(ops);
            }

        private:
            friend class syle::vcpu;

            void attach_typed(hvcpu *typed) noexcept {
                if (!_data)
                    return;
                _typed = typed;
                if (_typed && _native) {
                    uint64_t *gpr = nullptr;
                    uint32_t *resume = nullptr;
                    syle_lvn_native_ptrs(_native, &gpr, &resume);
                    _typed->on_native_bound(_native, gpr, resume);
                    _typed->bind_native_xcr0(_native, &native_xcr0_ops());
                }
            }

            void detach_typed() noexcept {
                if (_typed)
                    _typed->bind_native_xcr0(nullptr, nullptr);
                _typed = nullptr;
            }

            void close() noexcept {
                detach_typed();
                _data = nullptr;
                _native = nullptr;
                _debug = nullptr;
                _architecture = {};
            }

            class host_scope final {
                public:
                    host_scope(legacy_cpu_bank &cpu, const lvs_ops &ops) noexcept : _cpu(cpu), _ops(ops) {
                        _cpu._data->owner = _ops;
                        _cpu._data->host_dirty = true;
                    }

                    ~host_scope() noexcept {
                        if (_active && !_cpu.restore_host(&_ops))
                            __builtin_trap();
                    }

                    host_scope(const host_scope &) = delete;
                    host_scope &operator=(const host_scope &) = delete;
                    host_scope(host_scope &&) = delete;
                    host_scope &operator=(host_scope &&) = delete;

                    [[nodiscard]] lvs_result finish(lvs_result result) noexcept {
                        _active = false;
                        return _cpu.restore_host(&_ops) ? result : LVS_HOST_DIRTY;
                    }

                private:
                    legacy_cpu_bank &_cpu;
                    const lvs_ops _ops;
                    bool _active{true};
            };

            static const hvcpu::native_xcr0_ops &native_xcr0_ops() noexcept {
                static constexpr hvcpu::native_xcr0_ops kOps{
                    [](const void *ctx, uint64_t &out_xcr0) noexcept -> bool {
                        return syle_lvn_peek_xcr0_dirty(ctx, &out_xcr0);
                    },
                    [](void *ctx) noexcept { syle_lvn_clear_xcr0_dirty(ctx); },
                    [](void *ctx, uint64_t xcr0) noexcept { syle_lvn_mirror_xcr0(ctx, xcr0); },
                };
                return kOps;
            }

            static bool valid_ops(const lvs_ops *ops) noexcept {
                return ops && ops->save_fx && ops->load_fx && ops->read_msr && ops->write_msr && ops->enter;
            }

            static bool same_ops(const lvs_ops &a, const lvs_ops &b) noexcept {
                return a.ctx == b.ctx && a.save_fx == b.save_fx && a.load_fx == b.load_fx &&
                       a.read_msr == b.read_msr && a.write_msr == b.write_msr && a.enter == b.enter;
            }

            static bool capture_image(lvs_image &image, const lvs_ops &ops) noexcept {
                if (!ops.save_fx(ops.ctx, image.fx))
                    return false;
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    if (!ops.read_msr(ops.ctx, kLegacyMsrIds[i], &image.msr[i]))
                        return false;
                return true;
            }

            static uint32_t guest_field(cpu_register reg) noexcept {
                if (reg >= CPU_ES_SELECTOR && reg <= CPU_TR_SELECTOR)
                    return 0x800 + 2 * (reg - CPU_ES_SELECTOR);
                if (reg >= CPU_ES_BASE && reg <= CPU_TR_BASE)
                    return 0x6806 + 2 * (reg - CPU_ES_BASE);
                if (reg >= CPU_ES_LIMIT && reg <= CPU_TR_LIMIT)
                    return 0x4800 + 2 * (reg - CPU_ES_LIMIT);
                if (reg >= CPU_ES_ACCESS && reg <= CPU_TR_ACCESS)
                    return 0x4814 + 2 * (reg - CPU_ES_ACCESS);
                switch (reg) {
                    case CPU_RSP:
                        return 0x681c;
                    case CPU_RIP:
                        return 0x681e;
                    case CPU_RFLAGS:
                        return 0x6820;
                    case CPU_CR0:
                        return 0x6004;
                    case CPU_CR3:
                        return 0x6802;
                    case CPU_CR4:
                        return 0x6006;
                    case CPU_EFER:
                        return 0x2806;
                    case CPU_GDTR_BASE:
                        return 0x6816;
                    case CPU_IDTR_BASE:
                        return 0x6818;
                    case CPU_GDTR_LIMIT:
                        return 0x4810;
                    case CPU_IDTR_LIMIT:
                        return 0x4812;
                    case CPU_DR7:
                        return 0x681a;
                    case CPU_DEBUGCTL:
                        return 0x2802;
                    case CPU_PAT:
                        return 0x2804;
                    case CPU_SYSENTER_CS:
                        return 0x482a;
                    case CPU_SYSENTER_ESP:
                        return 0x6824;
                    case CPU_SYSENTER_EIP:
                        return 0x6826;
                    case CPU_INTERRUPTIBILITY:
                        return 0x4824;
                    case CPU_ACTIVITY:
                        return 0x4826;
                    case CPU_PENDING_DEBUG:
                        return 0x6822;
                    default:
                        return UINT32_MAX;
                }
            }

            [[nodiscard]] bool aligned() const noexcept {
                return _data && reinterpret_cast<uintptr_t>(_data) % alignof(lvs_state) == 0;
            }

            [[nodiscard]] lvs_result enter(const lvs_ops &ops) noexcept {
                if (!ops.load_fx(ops.ctx, _data->guest.fx))
                    return LVS_ENTRY_FAILED;
                for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
                    if (!ops.write_msr(ops.ctx, kLegacyMsrIds[i], _data->guest.msr[i]))
                        return LVS_ENTRY_FAILED;
                if (!ops.enter(ops.ctx))
                    return LVS_ENTRY_FAILED;
                _data->guest_valid = false;
                if (!capture_image(_data->guest, ops))
                    return LVS_GUEST_CAPTURE_FAILED;
                _data->guest_valid = true;
                return LVS_EXIT;
            }

            lvs_state *_data;
            hvcpu *_typed{};
            lvn_context *_native{};
            fbd_bank *_debug{};
            cpu_arch_backend _architecture{};
    };

}  // namespace syle::detail

#endif
