#include "vmx_nested_context.h"
#include "vmx_nested_engine.h"
#include "nested_local_invept.h"
#include "vmx_nested_vmcs_state.h"
#include "../vmx_backend.hpp"

namespace syle::vmx {

    namespace {

        constexpr uint64_t kVmxCr4PceBit = UINT64_C(1) << 8;

        bool ops_is_msr_supported(void *raw, uint32_t msr) {
            const auto *e = static_cast<const nested_engine *>(raw);
            return e && e->bound() && !e->released() && !e->failed() && nested_engine::is_msr_supported(msr);
        }

        syle_nested_status ops_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                           uint32_t insn_len, uint64_t qualification, uint64_t rflags) {
            auto *e = static_cast<nested_engine *>(raw);
            return e ? e->handle_virt_exit(cpu_id, reason, rip, insn_len, qualification, rflags) : SYLE_NESTED_FAULT;
        }

        syle_nested_status ops_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write, uint64_t *value) {
            auto *e = static_cast<nested_engine *>(raw);
            if (!e || !value)
                return SYLE_NESTED_FAULT;
            return e->handle_virt_msr(cpu_id, msr, write, *value);
        }

        syle_nested_status ops_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) {
            auto *e = static_cast<nested_engine *>(raw);
            if (!e)
                return SYLE_NESTED_FAULT;
            uint64_t local_consumed = 0;
            const syle_nested_status st = e->run_slice(cpu_id, budget, local_consumed);
            if (consumed)
                *consumed = local_consumed;
            return st;
        }

        bool ops_quiesce(void *raw) {
            auto *e = static_cast<nested_engine *>(raw);
            return e && e->quiesce();
        }

        bool ops_release(void *raw) {
            auto *e = static_cast<nested_engine *>(raw);
            return e && e->release();
        }

    }  // namespace

    bool nested_engine::is_msr_supported(uint32_t msr) noexcept {
        return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
    }

    bool nested_engine::read_capability_msr(uint32_t msr, const vmx_nested_caps_config &cfg, uint64_t &value) noexcept {
        constexpr uint32_t kPrimary = (1u << 2) | (1u << 3) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 11) |
                                      (1u << 15) | (1u << 16) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 24) |
                                      (1u << 29) | (1u << 31);
        uint32_t effective_msr = msr;
        if (cfg.windows_profile && effective_msr >= 0x48du && effective_msr <= 0x490u)
            effective_msr = 0x481u + (effective_msr - 0x48du);

        switch (effective_msr) {
            case 0x480u:
                value = NVMX_REVISION | (UINT64_C(4096) << 32) | (UINT64_C(6) << 50);
                if (cfg.windows_profile)
                    value |= UINT64_C(1) << 55;
                return true;
            case 0x481u:
                value = UINT64_C(9) << 32;
                if (cfg.vmx_timer_enabled)
                    value |= UINT64_C(1) << 38;
                return true;
            case 0x482u:
                value = static_cast<uint64_t>(kPrimary) << 32;
                return true;
            case 0x483u:
                value = UINT64_C(0x8204) << 32;
                if (cfg.windows_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 44;
                return true;
            case 0x484u:
                value = UINT64_C(0x204) << 32;
                if (cfg.windows_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 45;
                return true;
            case 0x491u:
            case 0x492u:
                value = 0;
                return true;
            case 0x485u:
                value = cfg.vmx_timer_enabled ? static_cast<uint64_t>(cfg.timer_shift) : 0u;
                return true;
            case 0x486u:
                value = 0x80000021u;
                return true;
            case 0x487u:
                value = 0xe005003fu;
                return true;
            case 0x488u:
                value = 0x2000u;
                return true;
            case 0x489u:
                value = 0x26f8u | kVmxCr4PceBit;
                if (cfg.windows_profile)
                    value |= cfg.extra_cr4;
                return true;
            case 0x48au:
                value = 0x2eu;
                return true;
            case 0x48bu:
                value = UINT64_C(2) << 32;
                if (cfg.windows_profile)
                    value |= UINT64_C(1) << 37;
                if (cfg.secondary_tsc_scaling)
                    value |= UINT64_C(1) << 39;
                return true;
            case 0x48cu:
                value = (1u << 6) | (1u << 14) | (1u << 20) | (1u << 25) | (1u << 26);
                if (cfg.windows_profile)
                    value |= (1u << 16) | (1u << 17) | (UINT64_C(0xf01) << 32);
                return true;
            default:
                return false;
        }
    }

    nvmx *nested_engine::find_parked(nvmx *parked, unsigned count, uint64_t page) noexcept {
        if (!parked)
            return nullptr;
        for (unsigned i = 0; i < count; ++i) {
            if (parked[i].active && parked[i].current == page)
                return &parked[i];
        }
        return nullptr;
    }

    bool nested_engine::bind_cleared_region(nvmx &vmcs, uint64_t page, bool clear, void *ram_ctx,
                                            bool (*read_ram)(void *, uint64_t, void *, size_t)) noexcept {
        if (!read_ram)
            return false;
        uint64_t tag = 0;
        uint64_t fields[NVMX_FIELDS]{};
        if (!read_ram(ram_ctx, page + 8u, &tag, sizeof(tag)))
            return false;
        if (tag != SYLE_VMX_CLEARED_VMCS12_TAG)
            return clear && nvmx_bind_cleared(&vmcs, page, nullptr);
        return read_ram(ram_ctx, page + 16u, fields, sizeof(fields)) && nvmx_bind_cleared(&vmcs, page, fields);
    }

    bool nested_engine::save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                            bool (*write_ram)(void *, uint64_t, const void *, size_t)) noexcept {
        if (!fields || !write_ram)
            return false;
        constexpr uint64_t kTag = SYLE_VMX_CLEARED_VMCS12_TAG;
        return write_ram(ram_ctx, page + 16u, fields, sizeof(uint64_t) * NVMX_FIELDS) &&
               write_ram(ram_ctx, page + 8u, &kTag, sizeof(kTag));
    }

    bool nested_engine::bind(const vmx_nested_host_hooks &hooks) noexcept {
        if (_tx.is_busy() || _tx.is_failed())
            return false;
        _hooks = hooks;
        _bound = true;
        _quiesced = false;
        _released = false;
        _tx.reset();
        return true;
    }

    syle_nested_ops nested_engine::ops() noexcept {
        return syle_nested_ops{
            this,
            ops_is_msr_supported,
            ops_handle_insn,
            ops_handle_msr,
            ops_enter_l2_slice,
            ops_quiesce,
            ops_release,
        };
    }

    syle_nested_status nested_engine::handle_virt_exit(uint32_t cpu_id, uint32_t reason, uint64_t rip,
                                                       uint32_t insn_len, uint64_t qualification,
                                                       uint64_t rflags) noexcept {
        if (!_bound || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        if (!_hooks.handle_insn) {
            guard.commit();
            return SYLE_NESTED_NOT_HANDLED;
        }
        const syle_nested_status st =
            _hooks.handle_insn(_hooks.ctx, cpu_id, reason, rip, insn_len, qualification, rflags);
        if (st == SYLE_NESTED_FAULT || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        guard.commit();
        return st;
    }

    syle_nested_status nested_engine::handle_virt_msr(uint32_t cpu_id, uint32_t msr, bool write,
                                                      uint64_t &value) noexcept {
        if (!_bound || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        if (!_hooks.handle_msr) {
            guard.commit();
            return SYLE_NESTED_NOT_HANDLED;
        }
        const syle_nested_status st = _hooks.handle_msr(_hooks.ctx, cpu_id, msr, write, &value);
        if (st == SYLE_NESTED_FAULT || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        guard.commit();
        return st;
    }

    syle_nested_status nested_engine::run_slice(uint32_t cpu_id, uint64_t budget, uint64_t &consumed) noexcept {
        if (!_bound || _quiesced || _released || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        detail::atomic_tx_guard guard(_tx, cpu_id);
        if (!guard.admitted())
            return SYLE_NESTED_FAULT;
        if (!_hooks.enter_l2_slice) {
            guard.commit();
            return SYLE_NESTED_NOT_HANDLED;
        }
        const syle_nested_status st = _hooks.enter_l2_slice(_hooks.ctx, cpu_id, budget, &consumed);
        if (st == SYLE_NESTED_FAULT || _tx.is_failed())
            return SYLE_NESTED_FAULT;
        guard.commit();
        return st;
    }

    bool nested_engine::quiesce() noexcept {
        if (!_bound || _released)
            return false;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        if (_hooks.quiesce && !_hooks.quiesce(_hooks.ctx)) {
            _tx.latch_failed();
            return false;
        }
        _quiesced = true;
        return true;
    }

    bool nested_engine::release() noexcept {
        if (!_bound)
            return false;
        if (_released)
            return true;
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return false;
        }
        if (_hooks.release && !_hooks.release(_hooks.ctx)) {
            _tx.latch_failed();
            return false;
        }
        _quiesced = true;
        _released = true;
        return true;
    }

}  // namespace syle::vmx

/* Thin C ABI bridge for legacy C firmware runtime callers. */
namespace {

    bool c_ops_is_msr_supported(void *raw, uint32_t msr) {
        const auto *e = static_cast<const vmx_nested_engine *>(raw);
        return e && e->bound && !e->released && !e->failed && syle::vmx::nested_engine::is_msr_supported(msr);
    }

    syle_nested_status c_ops_handle_insn(void *raw, uint32_t cpu_id, uint32_t reason, uint64_t rip, uint32_t insn_len,
                                         uint64_t qualification, uint64_t rflags) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.handle_insn)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st =
            e->hooks.handle_insn(e->hooks.ctx, cpu_id, reason, rip, insn_len, qualification, rflags);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    syle_nested_status c_ops_handle_msr(void *raw, uint32_t cpu_id, uint32_t msr, bool write, uint64_t *value) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed || !value)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.handle_msr)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st = e->hooks.handle_msr(e->hooks.ctx, cpu_id, msr, write, value);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    syle_nested_status c_ops_enter_l2_slice(void *raw, uint32_t cpu_id, uint64_t budget, uint64_t *consumed) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->quiesced || e->released || e->failed)
            return SYLE_NESTED_FAULT;
        if (!e->hooks.enter_l2_slice)
            return SYLE_NESTED_NOT_HANDLED;
        const syle_nested_status st = e->hooks.enter_l2_slice(e->hooks.ctx, cpu_id, budget, consumed);
        if (st == SYLE_NESTED_FAULT)
            e->failed = true;
        return st;
    }

    bool c_ops_quiesce(void *raw) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound || e->released)
            return false;
        if (e->hooks.quiesce && !e->hooks.quiesce(e->hooks.ctx)) {
            e->failed = true;
            return false;
        }
        e->quiesced = true;
        return true;
    }

    bool c_ops_release(void *raw) {
        auto *e = static_cast<vmx_nested_engine *>(raw);
        if (!e || !e->bound)
            return false;
        if (e->released)
            return true;
        if (e->hooks.release && !e->hooks.release(e->hooks.ctx)) {
            e->failed = true;
            return false;
        }
        e->quiesced = true;
        e->released = true;
        return true;
    }

}  // namespace

extern "C" {

bool vmx_nested_msr_supported(uint32_t msr) {
    return syle::vmx::nested_engine::is_msr_supported(msr);
}

bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value) {
    return cfg && value && syle::vmx::nested_engine::read_capability_msr(msr, *cfg, *value);
}

struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page) {
    return syle::vmx::nested_engine::find_parked(parked, count, page);
}

bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                    bool (*read_ram)(void *, uint64_t, void *, size_t)) {
    return vmcs && syle::vmx::nested_engine::bind_cleared_region(*vmcs, page, clear, ram_ctx, read_ram);
}

bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                    bool (*write_ram)(void *, uint64_t, const void *, size_t)) {
    return syle::vmx::nested_engine::save_cleared_region(page, fields, ram_ctx, write_ram);
}

bool vmx_nested_engine_bind(struct vmx_nested_engine *engine, const struct vmx_nested_host_hooks *hooks,
                            struct syle_nested_ops *out_ops) {
    if (!engine || !hooks || !out_ops)
        return false;
    *engine = vmx_nested_engine{*hooks, true, false, false, false};
    *out_ops = syle_nested_ops{
        engine,
        c_ops_is_msr_supported,
        c_ops_handle_insn,
        c_ops_handle_msr,
        c_ops_enter_l2_slice,
        c_ops_quiesce,
        c_ops_release,
    };
    return true;
}


#ifdef SYLE_NESTED_VMX
constinit struct nested_l1_context syle_nested_l1_bank[NESTED_L1_CPUS]{};
constinit struct vmx_nested_engine syle_nested_engine_storage{};
#endif

}  // extern "C"

namespace syle::vmx {

    namespace {
        inline nvmx *as_nvmx(backend::nested_vmcs_storage &s) noexcept {
            static_assert(sizeof(backend::nested_vmcs_storage) >= sizeof(nvmx) &&
                              alignof(backend::nested_vmcs_storage) >= alignof(nvmx),
                          "nested_vmcs_storage too small for nvmx");
            return reinterpret_cast<nvmx *>(s.bytes);
        }
        inline const nvmx *as_nvmx(const backend::nested_vmcs_storage &s) noexcept {
            return reinterpret_cast<const nvmx *>(s.bytes);
        }
    }  // namespace

    bool backend::nested_capability_msr(uint32_t msr, bool extended_profile, bool vmx_timer_enabled,
                                        uint64_t &val) noexcept {
        static_assert(backend::kDefaultNestedTimerShift == SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT,
                      "kDefaultNestedTimerShift mismatch");
        vmx_nested_caps_config cfg{};
        cfg.windows_profile = extended_profile;
        cfg.vmx_timer_enabled = vmx_timer_enabled;
        cfg.timer_shift = vmx_timer_enabled ? SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT : 0u;
        return vmx_nested_capability_msr(msr, &cfg, &val);
    }

    bool backend::nested_preempt_ticks(bool extended_profile, bool timer_enabled, uint64_t timer_deadline,
                                         uint64_t now_tsc, uint64_t &ticks_out) noexcept {
        auto sample_fn = [](void *ctx, uint64_t *out) -> bool {
            if (!ctx || !out)
                return false;
            *out = *static_cast<const uint64_t *>(ctx);
            return true;
        };
        return vmx_nested_preempt_ticks(extended_profile, timer_enabled, timer_deadline,
                                        SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT, &now_tsc, sample_fn, &ticks_out);
    }

    int backend::nested_invept_check_allcontexts(uint64_t type, uint64_t eptp, uint64_t high,
                                                 uint32_t maxphys) noexcept {
        const auto ist = nested_local_invept_check_allcontexts(type, eptp, high, maxphys);
        if (ist == NESTED_LOCAL_INVEPT_OK)
            return 0;
        if (ist == NESTED_LOCAL_INVEPT_UNSUPPORTED)
            return 2;
        return 1;
    }

    bool backend::nested_vmcs_init(nested_vmcs_storage &s, uint64_t on_region, uint64_t vmcs_region,
                                   uint32_t phys_bits) noexcept {
        return nvmx_init(as_nvmx(s), on_region, vmcs_region, phys_bits);
    }

    bool backend::nested_vmcs_running(const nested_vmcs_storage &s) noexcept {
        return as_nvmx(s)->running;
    }

    bool backend::nested_vmcs_entry_fail_status(nested_vmcs_storage &s, uint32_t error,
                                                uint64_t rflags, uint64_t &out_flags) noexcept {
        const auto fres = nvmx_entry_fail(as_nvmx(s), error, rflags);
        out_flags = fres.flags;
        return fres.status == NVMX_FAIL_VALID || fres.status == NVMX_FAIL_INVALID;
    }

    bool backend::nested_vmcs_has_root(const nested_vmcs_storage &s) noexcept {
        return as_nvmx(s)->root;
    }

    bool backend::nested_vmcs_can_bind_cleared(const nested_vmcs_storage &s, uint64_t operand) noexcept {
        const auto *n = as_nvmx(s);
        return n->root && !n->active && n->current == NVMX_NONE && operand != n->vmcs_region;
    }

    bool backend::nested_vmcs_bind_cleared(nested_vmcs_storage &s, uint64_t operand) noexcept {
        return nvmx_bind_cleared(as_nvmx(s), operand, nullptr);
    }

    uint64_t backend::nested_vmcs_current_gpa(const nested_vmcs_storage &s) noexcept {
        const auto *n = as_nvmx(s);
        return (n->current != NVMX_NONE) ? n->current : n->vmcs_region;
    }

    bool backend::nested_vmcs_peek(const nested_vmcs_storage &s, uint32_t field, uint64_t &val) noexcept {
        return nvmx_peek(as_nvmx(s), field, &val);
    }

    bool backend::nested_vmcs_exit_store(nested_vmcs_storage &s, uint32_t field, uint64_t val) noexcept {
        return nvmx_exit_store(as_nvmx(s), field, val);
    }

    bool backend::nested_vmcs_failed_entry_finish(nested_vmcs_storage &s, uint32_t reason,
                                                  uint64_t qual) noexcept {
        return nvmx_failed_entry_finish(as_nvmx(s), reason, qual);
    }

    bool backend::nested_vmcs_failed_entry_reflect(nested_vmcs_storage &s, uint32_t reason,
                                                   uint64_t qual) noexcept {
        return nvmx_failed_entry_reflect(as_nvmx(s), reason, qual);
    }

    bool backend::nested_vmcs_entry_cancel(nested_vmcs_storage &s) noexcept {
        return nvmx_entry_cancel(as_nvmx(s));
    }

    bool backend::nested_vmcs_entry_commit(nested_vmcs_storage &s) noexcept {
        return nvmx_entry_commit(as_nvmx(s));
    }

    bool backend::nested_vmcs_return_from_l2(nested_vmcs_storage &s) noexcept {
        return nvmx_return_from_l2(as_nvmx(s));
    }

    bool backend::nested_vmcs_invept_result(nested_vmcs_storage &s, bool valid, uint64_t rflags,
                                            uint64_t &out_flags, bool &out_ud) noexcept {
        const auto res = nvmx_invept_result(as_nvmx(s), valid, rflags);
        out_flags = res.flags;
        out_ud = (res.status == NVMX_FAULT_UD);
        return true;
    }

    uint64_t backend::nested_vmcs_entry_fail(nested_vmcs_storage &s, uint32_t error,
                                             uint64_t rflags) noexcept {
        return nvmx_entry_fail(as_nvmx(s), error, rflags).flags;
    }

    backend::nested_exec_status backend::nested_vmcs_execute(nested_vmcs_storage &s, nested_op op,
                                                             uint64_t operand, uint64_t field,
                                                             uint64_t value, uint64_t flags,
                                                             uint64_t &out_value, uint64_t &out_flags) noexcept {
        nvmx_request req{};
        req.op = static_cast<enum nvmx_op>(static_cast<uint32_t>(op));
        req.operand = operand;
        req.field = field;
        req.value = value;
        req.flags = flags;
        req.region_revision = NVMX_REVISION;
        const auto res = nvmx_execute(as_nvmx(s), req);
        out_value = res.value;
        out_flags = res.flags;
        switch (res.status) {
            case NVMX_SUCCESS: return nested_exec_status::success;
            case NVMX_FAIL_INVALID: return nested_exec_status::fail_invalid;
            case NVMX_FAIL_VALID: return nested_exec_status::fail_valid;
            case NVMX_FAULT_UD: return nested_exec_status::fault_ud;
            case NVMX_FAULT_GP: return nested_exec_status::fault_gp;
            case NVMX_UNSUPPORTED: return nested_exec_status::unsupported;
            case NVMX_ENTRY_REQUEST: return nested_exec_status::entry_request;
            default: return nested_exec_status::unsupported;
        }
    }

}  // namespace syle::vmx
