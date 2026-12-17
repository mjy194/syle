#include "vmx_nested_context.h"
#include "vmx_nested_engine.h"
#include "../vmx_backend.hpp"

namespace {

    constexpr uint64_t kVmxCr4PceBit = UINT64_C(1) << 8;

    bool is_msr_supported(uint32_t msr) noexcept {
        return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
    }

    bool read_capability_msr(uint32_t msr, const vmx_nested_caps_config &cfg, uint64_t &value) noexcept {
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

    nvmx *find_parked(nvmx *parked, unsigned count, uint64_t page) noexcept {
        if (!parked)
            return nullptr;
        for (unsigned i = 0; i < count; ++i) {
            if (parked[i].active && parked[i].current == page)
                return &parked[i];
        }
        return nullptr;
    }

    bool bind_cleared_region(nvmx &vmcs, uint64_t page, bool clear, void *ram_ctx,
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

    bool save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                            bool (*write_ram)(void *, uint64_t, const void *, size_t)) noexcept {
        if (!fields || !write_ram)
            return false;
        constexpr uint64_t kTag = SYLE_VMX_CLEARED_VMCS12_TAG;
        return write_ram(ram_ctx, page + 16u, fields, sizeof(uint64_t) * NVMX_FIELDS) &&
               write_ram(ram_ctx, page + 8u, &kTag, sizeof(kTag));
    }

}  // namespace

/* Thin C ABI bridge for legacy C firmware runtime callers. */
namespace {

    bool c_ops_is_msr_supported(void *raw, uint32_t msr) {
        const auto *e = static_cast<const vmx_nested_engine *>(raw);
        return e && e->bound && !e->released && !e->failed && is_msr_supported(msr);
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
    return is_msr_supported(msr);
}

bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value) {
    return cfg && value && read_capability_msr(msr, *cfg, *value);
}

struct nvmx *vmx_nested_find_parked(struct nvmx *parked, unsigned count, uint64_t page) {
    return find_parked(parked, count, page);
}

bool vmx_nested_bind_cleared_region(struct nvmx *vmcs, uint64_t page, bool clear, void *ram_ctx,
                                    bool (*read_ram)(void *, uint64_t, void *, size_t)) {
    return vmcs && bind_cleared_region(*vmcs, page, clear, ram_ctx, read_ram);
}

bool vmx_nested_save_cleared_region(uint64_t page, const uint64_t fields[NVMX_FIELDS], void *ram_ctx,
                                    bool (*write_ram)(void *, uint64_t, const void *, size_t)) {
    return save_cleared_region(page, fields, ram_ctx, write_ram);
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

    bool backend::read_nested_msr(void *ctx, uint32_t msr, uint64_t &val) noexcept {
        const auto *n = static_cast<const nested *>(ctx);
        bool extended = false, timer = false;
        if (!n || !n->runtime_profile(extended, timer))
            return false;
        if (msr == 0x3au) {
            val = UINT64_C(0x5);
            return true;
        }
        return nested_capability_msr(msr, extended, timer, val);
    }

}  // namespace syle::vmx
