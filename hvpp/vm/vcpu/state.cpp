#include "../../hv/abi/hw_field.h"
#include "state.h"

#include "../../hv/abi/cpu_abi.h"
#include "vcpu.hpp"

/* Language ABI for existing native, Windows and Nested callers.
 * Legacy C-bank state machine lives in vm/vcpu/legacy_bank.hpp (Phase D2). */
extern "C" bool syle_hvcpu_init(lvs_state *data) {
    syle::detail::legacy_cpu_bank cpu(data);
    return cpu.init();
}

extern "C" bool syle_hvcpu_restore_host(lvs_state *data, const lvs_ops *ops) {
    syle::detail::legacy_cpu_bank cpu(data);
    return cpu.restore_host(ops);
}

extern "C" lvs_result syle_hvcpu_run_raw(lvs_state *data, const lvs_ops *ops) {
    syle::detail::legacy_cpu_bank cpu(data);
    return cpu.run(ops);
}

extern "C" cpu_control_result cpu_control_commit(cpu_control_state *current, const cpu_control_state *next,
                                                 const cpu_fixed_bits *caps, const cpu_vmcs_io *io) {
    if (!current || !next || !caps || !io)
        return CPU_CONTROL_REJECTED;
    return syle::detail::commit_cpu_controls(*current, *io, *next, *caps);
}

bool lvs_init(struct lvs_state *state) {
    return syle_hvcpu_init(state);
}

enum lvs_result lvs_run(struct lvs_state *state, const struct lvs_ops *ops) {
    return syle_hvcpu_run(state, ops);
}

bool lvs_restore_host(struct lvs_state *state, const struct lvs_ops *ops) {
    return syle_hvcpu_restore_host(state, ops);
}

namespace {
    constexpr unsigned native_index[16] = {0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
}

namespace syle {
    bool cpu_registers::read(unsigned reg, uint64_t &value) const noexcept {
        if (!_gpr || reg > 15)
            return false;
        if (reg != 4) {
            value = _gpr[native_index[reg]];
            return true;
        }
        uint64_t next;
        if (!_io.read || !_io.read(_io.context, syle_hw_field_id(SYLE_HW_GUEST_RSP), &next))
            return false;
        value = next;
        return true;
    }

    bool cpu_registers::write(unsigned reg, uint64_t value) noexcept {
        if (!_gpr || reg > 15)
            return false;
        if (reg == 4)
            return _io.write && _io.write(_io.context, syle_hw_field_id(SYLE_HW_GUEST_RSP), value);
        _gpr[native_index[reg]] = value;
        return true;
    }

}  // namespace syle

extern "C" bool cpu_gpr_read(const uint64_t *regs, unsigned index, uint64_t *out, void *context,
                             bool (*read)(void *, uint32_t, uint64_t *)) {
    if (!out)
        return false;
    syle::cpu_registers bank(const_cast<uint64_t *>(regs), {context, read, nullptr});
    return bank.read(index, *out);
}

extern "C" bool cpu_gpr_write(uint64_t *regs, unsigned index, uint64_t value, void *context,
                              bool (*write)(void *, uint32_t, uint64_t)) {
    syle::cpu_registers bank(regs, {context, nullptr, write});
    return bank.write(index, value);
}

extern "C" bool cpu_local_events_valid(const vcpu_gp_event *gp, const vcpu_debug_pf *pf,
                                       const struct vcpu_event_commit *event) {
    return gp && pf && event && syle::cpu_entry_state::events_valid(*gp, *pf, *event);
}

#include "../../hv/hvcpu.hpp"
#include "ext/pmu.h"

namespace syle {
    bool cpu_state::pending() const noexcept {
        if (_extended_dirty)
            return true;
        for (bool dirty : _dirty)
            if (dirty)
                return true;
        return false;
    }

    bool cpu_state::select() noexcept {
        if (_failed || _running)
            return false;
        const auto identity = _hardware->state_identity();
        if (!identity || (pending() && _identity != identity))
            return false;
        _identity = identity;
        return true;
    }

    bool cpu_state::read(cpu_register reg, uint64_t &out) noexcept {
        if (static_cast<unsigned>(reg) >= CPU_REGISTER_COUNT || !select())
            return false;
        uint64_t value;
        if (_dirty[reg])
            value = _registers[reg];
        else if (_extended_dirty && reg >= CPU_STAR && reg <= CPU_TSC_AUX)
            value = _extended.msr[reg - CPU_STAR];
        else if (!_hardware->read_register(reg, value))
            return false;
        _registers[reg] = value;
        out = value;
        return true;
    }

    bool cpu_state::stage(cpu_register reg, uint64_t value) noexcept {
        uint64_t old;
        if (!read(reg, old))
            return false;  // Also checks support in this CPU profile.
        if (reg >= CPU_ES_SELECTOR && reg <= CPU_TR_SELECTOR && value > 0xffff)
            return false;
        if (((reg >= CPU_ES_LIMIT && reg <= CPU_TR_ACCESS) || reg == CPU_GDTR_LIMIT || reg == CPU_IDTR_LIMIT ||
             reg == CPU_SYSENTER_CS || reg == CPU_INTERRUPTIBILITY || reg == CPU_ACTIVITY) &&
            value > UINT32_MAX)
            return false;
        // Current native backend does not switch active debug breakpoints.
        if ((reg == CPU_DR7 && value != 0x400) || (reg == CPU_DEBUGCTL && value))
            return false;
        if (reg == CPU_DR6) {
            const uint64_t fixed = value & ~(UINT64_C(1) << 14);
            if (fixed != 0 && fixed != UINT64_C(0xffff0ff0))
                return false;
        }
        if (reg == CPU_XCR0 && value != 1 && value != 3)
            return false;
        if ((reg == CPU_PMC0 || reg == CPU_PMC1) && value > GPM_MASK)
            return false;
        if ((reg == CPU_PERFEVTSEL0 || reg == CPU_PERFEVTSEL1) && value > UINT32_MAX)
            return false;
        if ((reg == CPU_PERF_GLOBAL_CTRL || reg == CPU_PERF_GLOBAL_STATUS) && value > GPM_GLOBAL_MASK)
            return false;
        if (reg == CPU_PERF_PMI_PENDING && value > 1)
            return false;
        _registers[reg] = value;
        _dirty[reg] = true;
        return true;
    }

    bool cpu_state::read_extended(lvs_image &out) noexcept {
        if (!select())
            return false;
        if (!_extended_dirty && !_hardware->read_extended(_extended))
            return false;
        out = _extended;
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            if (_dirty[CPU_STAR + i])
                out.msr[i] = _registers[CPU_STAR + i];
        return true;
    }

    bool cpu_state::stage_extended(const lvs_image &image) noexcept {
        if (!select())
            return false;
        _extended = image;
        _extended_dirty = true;
        // Last writer wins across the register and extended-image interfaces.
        for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
            _dirty[CPU_STAR + i] = false;
        return true;
    }

    bool cpu_state::prepare() noexcept {
        if (_failed || _running || _hardware->quarantined())
            return false;
        if (!pending()) {
            _running = true;
            return true;
        }
        if (!select()) {
            _failed = true;
            return false;
        }
        _running = true;
        // Capture unchanged controls before any write. IA32e/LMA are derived from
        // CR0.PG and EFER.LME, never accepted as independent, inconsistent bits.
        const cpu_register controls[] = {CPU_CR0, CPU_CR3, CPU_CR4, CPU_EFER};
        bool mode = false;
        for (auto reg : controls)
            mode |= _dirty[reg];
        if (mode) {
            uint64_t values[4];
            for (unsigned i = 0; i < 4; ++i) {
                const auto reg = controls[i];
                if (_dirty[reg])
                    values[i] = _registers[reg];
                else if (!_hardware->read_register(reg, values[i])) {
                    _failed = true;
                    return false;
                }
            }
            const bool ia32e = (values[0] & (UINT64_C(1) << 31)) && (values[3] & (UINT64_C(1) << 8));
            const cpu_control_state next{values[0], values[1], values[2],
                                         (values[3] & ~UINT64_C(0x400)) | (ia32e ? UINT64_C(0x400) : 0), ia32e};
            if (!_hardware->write_controls(next)) {
                _failed = true;
                return false;
            }
        }
        if (_extended_dirty && !_hardware->write_extended(_extended)) {
            _failed = true;
            return false;
        }
        for (unsigned i = 0; i < CPU_REGISTER_COUNT; ++i) {
            const auto reg = static_cast<cpu_register>(i);
            if (!_dirty[i] || reg == CPU_CR0 || reg == CPU_CR3 || reg == CPU_CR4 || reg == CPU_EFER)
                continue;
            if (!_hardware->write_register(reg, _registers[i])) {
                _failed = true;
                return false;
            }
        }
        for (auto &dirty : _dirty)
            dirty = false;
        _extended_dirty = false;
        return true;
    }

    void cpu_state::exited(bool captured) noexcept {
        _running = false;
        _identity = 0;
        if (!captured)
            _failed = true;
        // Clean reads always refresh from the backend, including changes made by
        // the C exit handlers after this call. Pending state was consumed at entry.
    }
}  // namespace syle

extern "C" lvs_result syle_hvcpu_run(lvs_state *data, const lvs_ops *ops) {
    if (data && data->execution)
        return static_cast<syle::vcpu *>(data->execution)->run(ops);
    syle::detail::legacy_cpu_bank cpu(data);
    return cpu.run(ops);
}

extern "C" lvs_result syle_vcpu_run_with(lvs_state *data, const lvs_ops *ops, void *context,
                                         lvs_result (*execute)(void *, lvs_state *, const lvs_ops *)) {
    if (!data || !ops || !execute)
        return LVS_BAD_STATE;
    if (data->execution)
        return static_cast<syle::vcpu *>(data->execution)->run(ops, execute, context);
    return execute(context, data, ops);
}

extern "C" bool syle_vcpu_bind_state(lvs_state *bank, const cpu_state_binding *state) {
    return bank && bank->execution && state && static_cast<syle::vcpu *>(bank->execution)->bind_state(*state);
}

extern "C" bool syle_vcpu_bind_architecture(lvs_state *bank, const cpu_arch_backend *backend) {
    return bank && bank->execution && backend &&
           static_cast<syle::vcpu *>(bank->execution)->bind_architecture(*backend);
}

extern "C" bool syle_vcpu_read_register(lvs_state *bank, cpu_register reg, uint64_t *out) {
    if (!bank || !bank->execution || !out)
        return false;
    auto *state = static_cast<syle::vcpu *>(bank->execution)->state();
    return state && state->read(reg, *out);
}

extern "C" bool syle_vcpu_stage_register(lvs_state *bank, cpu_register reg, uint64_t value) {
    if (!bank || !bank->execution)
        return false;
    auto *state = static_cast<syle::vcpu *>(bank->execution)->state();
    return state && state->stage(reg, value);
}
