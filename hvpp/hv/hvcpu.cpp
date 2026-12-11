#include "hvcpu.hpp"

#include "abi/cpu_abi.h"
#include "abi/msr_list.h"
#include "abi/arch_state.h"
#include "vmx/cpu_native.h"

const uint32_t lvs_msr_ids[LVS_MSR_COUNT] = {0xc0000081u, 0xc0000082u, 0xc0000083u,
                                             0xc0000084u, 0xc0000102u, 0xc0000103u};

namespace {

    bool valid(const lvs_ops *ops) noexcept {
        return ops && ops->save_fx && ops->load_fx && ops->read_msr && ops->write_msr && ops->enter;
    }

    bool same(const lvs_ops &a, const lvs_ops &b) noexcept {
        return a.ctx == b.ctx && a.save_fx == b.save_fx && a.load_fx == b.load_fx && a.read_msr == b.read_msr &&
               a.write_msr == b.write_msr && a.enter == b.enter;
    }

    bool capture(lvs_image &image, const lvs_ops &ops) noexcept {
        if (!ops.save_fx(ops.ctx, image.fx))
            return false;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (!ops.read_msr(ops.ctx, lvs_msr_ids[i], &image.msr[i]))
                return false;
        return true;
    }

}  // namespace

namespace syle {

    // Normal control flow explicitly reports restoration failure to the existing
    // fail-stop/retry caller. The destructor covers any future early-return path:
    // it must not let ordinary host execution escape with an un-restored image.
    class hvcpu::host_scope final {
        public:
            host_scope(hvcpu &cpu, const lvs_ops &ops) noexcept : _cpu(cpu), _ops(ops) {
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
            hvcpu &_cpu;
            const lvs_ops _ops;
            bool _active{true};
    };

    bool hvcpu::aligned() const noexcept {
        return _data && reinterpret_cast<uintptr_t>(_data) % alignof(lvs_state) == 0;
    }

    bool hvcpu::init() noexcept {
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

    bool hvcpu::restore_host(const lvs_ops *ops) noexcept {
        if (!aligned() || !valid(ops) || !_data->ready)
            return false;
        if (!_data->host_dirty)
            return true;
        if (!same(_data->owner, *ops))
            return false;
        bool ok = true;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (!ops->write_msr(ops->ctx, lvs_msr_ids[i], _data->host.msr[i]))
                ok = false;
        if (!ops->load_fx(ops->ctx, _data->host.fx))
            ok = false;
        if (ok)
            _data->host_dirty = false;
        return ok;
    }

    lvs_result hvcpu::enter(const lvs_ops &ops) noexcept {
        if (!ops.load_fx(ops.ctx, _data->guest.fx))
            return LVS_ENTRY_FAILED;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (!ops.write_msr(ops.ctx, lvs_msr_ids[i], _data->guest.msr[i]))
                return LVS_ENTRY_FAILED;
        if (!ops.enter(ops.ctx))
            return LVS_ENTRY_FAILED;
        _data->guest_valid = false;
        if (!capture(_data->guest, ops))
            return LVS_GUEST_CAPTURE_FAILED;
        _data->guest_valid = true;
        return LVS_EXIT;
    }

    lvs_result hvcpu::run(const lvs_ops *ops) noexcept {
        if (!aligned() || !valid(ops) || !_data->ready || !_data->guest_valid || _data->host_dirty)
            return LVS_BAD_STATE;
        // Backend callbacks/context are copied before any callback can mutate the
        // supplied ops object. The retained bank owns the same snapshot on retry.
        const lvs_ops req = *ops;
        if (!capture(_data->host, req))
            return LVS_CAPTURE_FAILED;
        host_scope restore(*this, req);
        return restore.finish(enter(req));
    }

    lvs_result hvcpu::run_list(const lvs_ops *ops, hv_msr_lists &lists, uint64_t &cached_slice,
                               uint64_t slice) noexcept {
        if (!aligned() || !valid(ops) || !_data->ready || !_data->guest_valid || _data->host_dirty || !slice)
            return LVS_BAD_STATE;
        const lvs_ops req = *ops;
        if (cached_slice == slice && !same(_data->owner, req))
            return LVS_BAD_STATE;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (lists.guest[i].msr != lvs_msr_ids[i] || lists.host[i].msr != lvs_msr_ids[i] ||
                lists.guest[i].reserved || lists.host[i].reserved)
                return LVS_BAD_STATE;
        if (!req.save_fx(req.ctx, _data->host.fx))
            return LVS_CAPTURE_FAILED;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) {
            if (cached_slice != slice) {
                if (!req.read_msr(req.ctx, lvs_msr_ids[i], &_data->host.msr[i]))
                    return LVS_CAPTURE_FAILED;
                lists.host[i].value = _data->host.msr[i];
            }
            lists.guest[i].value = _data->guest.msr[i];
        }
        cached_slice = slice;
        _data->owner = req;
        _data->host_dirty = true;
        if (!req.load_fx(req.ctx, _data->guest.fx) || !req.enter(req.ctx))
            return restore_host(&req) ? LVS_ENTRY_FAILED : LVS_HOST_DIRTY;
        _data->guest_valid = false;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            _data->guest.msr[i] = lists.guest[i].value;
        if (!req.save_fx(req.ctx, _data->guest.fx))
            return restore_host(&req) ? LVS_GUEST_CAPTURE_FAILED : LVS_HOST_DIRTY;
        _data->guest_valid = true;
        // A real VM exit has loaded the host MSR list; only FX remains to restore.
        if (!req.load_fx(req.ctx, _data->host.fx))
            return LVS_HOST_DIRTY;
        _data->host_dirty = false;
        return LVS_EXIT;
    }


    bool hvcpu::bind_nested(const syle_nested_ops &ops) noexcept {
        if (!ops.ctx)
            return false;
        if (_nested_bound) {
            return _nested.ctx == ops.ctx && _nested.is_msr_supported == ops.is_msr_supported &&
                   _nested.handle_insn == ops.handle_insn && _nested.handle_msr == ops.handle_msr &&
                   _nested.enter_l2_slice == ops.enter_l2_slice && _nested.quiesce == ops.quiesce &&
                   _nested.release == ops.release;
        }
        _nested = ops;
        _nested_bound = true;
        return true;
    }

    syle_nested_status hvcpu::handle_virt_exit(uint32_t cpu_id, uint32_t reason, uint64_t rip, uint32_t insn_len,
                                               uint64_t qualification, uint64_t rflags) noexcept {
        if (!_nested_bound || !_nested.handle_insn)
            return SYLE_NESTED_NOT_HANDLED;
        return _nested.handle_insn(_nested.ctx, cpu_id, reason, rip, insn_len, qualification, rflags);
    }

    syle_nested_status hvcpu::handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write, uint64_t &value) noexcept {
        if (!_nested_bound)
            return SYLE_NESTED_NOT_HANDLED;
        if (_nested.is_msr_supported && !_nested.is_msr_supported(_nested.ctx, msr))
            return SYLE_NESTED_NOT_HANDLED;
        if (!_nested.handle_msr)
            return SYLE_NESTED_NOT_HANDLED;
        return _nested.handle_msr(_nested.ctx, cpu_id, msr, write, &value);
    }

    bool hvcpu::quiesce_nested() noexcept {
        if (!_nested_bound)
            return true;
        return !_nested.quiesce || _nested.quiesce(_nested.ctx);
    }

    bool hvcpu::release_nested() noexcept {
        if (!_nested_bound)
            return true;
        if (_nested.release && !_nested.release(_nested.ctx))
            return false;
        _nested = {};
        _nested_bound = false;
        return true;
    }

}  // namespace syle


extern "C" bool syle_hvcpu_init(lvs_state *data) {
    syle::hvcpu cpu(data);
    return cpu.init();
}

extern "C" bool syle_hvcpu_restore_host(lvs_state *data, const lvs_ops *ops) {
    syle::hvcpu cpu(data);
    return cpu.restore_host(ops);
}

extern "C" lvs_result syle_hvcpu_run_raw(lvs_state *data, const lvs_ops *ops) {
    syle::hvcpu cpu(data);
    return cpu.run(ops);
}

extern "C" lvs_result syle_hvcpu_run_list(lvs_state *data, const lvs_ops *ops, hv_msr_lists *lists,
                                          uint64_t *cached_slice, uint64_t slice) {
    if (!lists || !cached_slice)
        return LVS_BAD_STATE;
    syle::hvcpu cpu(data);
    return cpu.run_list(ops, *lists, *cached_slice, slice);
}

namespace {
    cpu_control_result commit_cpu_controls(cpu_control_state &state, const cpu_vmcs_io &io,
                                           const cpu_control_state &next, const cpu_fixed_bits &caps) noexcept {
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
}  // namespace

extern "C" cpu_control_result cpu_control_commit(cpu_control_state *current, const cpu_control_state *next,
                                                 const cpu_fixed_bits *caps, const cpu_vmcs_io *io) {
    if (!current || !next || !caps || !io)
        return CPU_CONTROL_REJECTED;
    return commit_cpu_controls(*current, *io, *next, *caps);
}

namespace {
    uint32_t guest_field(cpu_register reg) noexcept {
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

    constexpr unsigned gpr_index[16] = {0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
}  // namespace

namespace syle {
    bool hvcpu::bind_native(lvn_context *native, fbd_bank *debug) noexcept {
        if (!native || !debug || (_native && (_native != native || _debug != debug)))
            return false;
        _native = native;
        _debug = debug;
        return true;
    }

    bool hvcpu::bind_architecture(const cpu_arch_backend &backend) noexcept {
        if (!_native || !backend.vmcs.read || !backend.vmcs.write || !backend.identity || !backend.controls)
            return false;
        if (_architecture.identity) {
            const auto &a = _architecture;
            const auto &b = backend;
            return a.vmcs.context == b.vmcs.context && a.vmcs.read == b.vmcs.read && a.vmcs.write == b.vmcs.write &&
                   a.identity == b.identity && a.controls == b.controls && a.fixed.cr0_fixed0 == b.fixed.cr0_fixed0 &&
                   a.fixed.cr0_fixed1 == b.fixed.cr0_fixed1 && a.fixed.cr4_fixed0 == b.fixed.cr4_fixed0 &&
                   a.fixed.cr4_fixed1 == b.fixed.cr4_fixed1;
        }
        _architecture = backend;
        return true;
    }

    uint64_t hvcpu::state_identity() const noexcept {
        if (!_data || !_data->ready || !_data->guest_valid || _data->host_dirty)
            return 0;
        // Software-only test/probe CPUs have no VMCS. Their bank is the identity.
        return _architecture.identity ? _architecture.identity(_architecture.vmcs.context)
                                      : reinterpret_cast<uintptr_t>(_data);
    }

    bool hvcpu::read_register(cpu_register reg, uint64_t &out) const noexcept {
        if (!state_identity())
            return false;
        if (reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) {
            if (!_native)
                return false;
            out = _native->gpr[gpr_index[reg]];
            return true;
        }
        if (reg == CPU_CR2) {
            if (!_native)
                return false;
            out = _native->cr2;
            return true;
        }
        if (reg >= CPU_DR0 && reg <= CPU_DR3) {
            if (!_debug)
                return false;
            out = _debug->address[reg - CPU_DR0];
            return true;
        }
            if (reg == CPU_DR6) {
                if (!_native)
                    return false;
                out = _native->guest_dr6;
                return true;
            }
            if (reg == CPU_XCR0) {
                if (!_native || !(_native->extra_cr4 & (1u << 18)))
                    return false;
                out = _native->guest_xcr0;
                return true;
            }
            if (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING) {
                if (!_native)
                    return false;
                const auto &pmu = _native->pmu;
                if (reg <= CPU_PMC1)
                    out = pmu.counter[reg - CPU_PMC0];
                else if (reg <= CPU_PERFEVTSEL1)
                    out = pmu.select[reg - CPU_PERFEVTSEL0];
                else if (reg == CPU_PERF_GLOBAL_CTRL)
                    out = pmu.global;
                else if (reg == CPU_PERF_GLOBAL_STATUS)
                    out = pmu.status;
                else
                    out = pmu.pmi;
                return true;
            }

        if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
            out = _data->guest.msr[reg - CPU_STAR];
            return true;
        }
        const auto field = guest_field(reg);
        return field != UINT32_MAX && _architecture.vmcs.read &&
               _architecture.vmcs.read(_architecture.vmcs.context, field, &out);
    }

    bool hvcpu::write_register(cpu_register reg, uint64_t value) noexcept {
        if (!state_identity())
            return false;
        if (reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) {
            if (!_native)
                return false;
            _native->gpr[gpr_index[reg]] = value;
            return true;
        }
        if (reg == CPU_CR2) {
            if (!_native)
                return false;
            _native->cr2 = value;
            return true;
        }
        if (reg >= CPU_DR0 && reg <= CPU_DR3) {
            if (!_debug)
                return false;
            _debug->address[reg - CPU_DR0] = value;
            return true;
        }
            if (reg == CPU_DR6) {
                if (!_native)
                    return false;
                _native->guest_dr6 = value;
                return true;
            }
            if (reg == CPU_XCR0) {
                if (!_native || !(_native->extra_cr4 & (1u << 18)))
                    return false;
                _native->guest_xcr0 = value;
                return true;
            }
            if (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING) {
                if (!_native)
                    return false;
                auto &pmu = _native->pmu;
                if (reg <= CPU_PMC1)
                    pmu.counter[reg - CPU_PMC0] = value;
                else if (reg <= CPU_PERFEVTSEL1)
                    pmu.select[reg - CPU_PERFEVTSEL0] = value;
                else if (reg == CPU_PERF_GLOBAL_CTRL)
                    pmu.global = value;
                else if (reg == CPU_PERF_GLOBAL_STATUS)
                    pmu.status = value;
                else
                    pmu.pmi = value;
                return true;
            }

        if (reg >= CPU_STAR && reg <= CPU_TSC_AUX) {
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

    bool hvcpu::write_controls(const cpu_control_state &state) noexcept {
        if (!state_identity() || !_architecture.controls)
            return false;
        return commit_cpu_controls(*_architecture.controls, _architecture.vmcs, state, _architecture.fixed) ==
               CPU_CONTROL_COMMITTED;
    }

    bool hvcpu::read_extended(lvs_image &image) const noexcept {
        if (!state_identity())
            return false;
        image = _data->guest;
        return true;
    }

    bool hvcpu::write_extended(const lvs_image &image) noexcept {
        if (!state_identity())
            return false;
        _data->guest = image;
        return true;
    }
}  // namespace syle

namespace syle {
    void hvcpu::invalidate_exit() noexcept {
        if (_native)
            _native->exit = {};
    }

    bool hvcpu::read_exit(cpu_exit_snapshot &out) const noexcept {
        if (!_native || !_data || _data->host_dirty || !(_native->exit.valid & CPU_EXIT_BASIC))
            return false;
        out = _native->exit;
        return true;
    }
}  // namespace syle

lvs_result syle_msr_list_run_cpu(syle_msr_list *lists, unsigned count, unsigned id, uint64_t slice,
                                lvs_state *state, const lvs_ops *ops) {
    if (id >= count)
        return LVS_BAD_STATE;
    auto &list = lists[id];
    if (!list.active)
        return syle_hvcpu_run_raw(state, ops);
    return syle_hvcpu_run_list(state, ops, list.active, &list.slice, slice);
}

extern "C" bool syle_lvn_context_ready(const struct lvn_context *n) {
    return n && n->enabled && n->resume <= 1;
}
