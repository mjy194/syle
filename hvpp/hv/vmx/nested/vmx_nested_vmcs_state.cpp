#include "vmx_nested_vmcs_state.h"

#include "../../abi/arch_state.h"

namespace syle::vmx {

    namespace {

        bool is_canonical(uint64_t addr) noexcept {
            const uint64_t top = addr >> 47;
            return top == 0u || top == 0x1ffffu;
        }

    }  // namespace

    bool batch_add(nested_vmcs_batch &batch, uint32_t field, uint64_t value) noexcept {
        if (batch.count >= SYLE_VMX_NESTED_MAX_FIELDS)
            return false;
        const unsigned i = batch.count++;
        batch.entry[i].field = field;
        batch.entry[i].value = value;
        return true;
    }

    bool event_has_len(uint64_t info) noexcept {
        const unsigned type = static_cast<unsigned>((info >> 8) & 7u);
        return (info & (1u << 31)) != 0u && type >= 4u && type <= 6u;
    }

    bool event_valid(uint64_t info) noexcept {
        if (!(info & (1u << 31)))
            return true;
        if (info & ~UINT64_C(0x80000fff))
            return false;
        const unsigned type = static_cast<unsigned>((info >> 8) & 7u);
        const unsigned vector = static_cast<unsigned>(info & 255u);
        if (type == 0u || type == 4u)
            return !(info & (1u << 11));
        if (type == 2u)
            return vector == 2u && !(info & (1u << 11));
        if (type == 5u)
            return vector == 1u && !(info & (1u << 11));
        if (type == 6u)
            return (vector == 3u || vector == 4u) && !(info & (1u << 11));
        if (type != 3u || vector >= 32u)
            return false;
        constexpr uint32_t kErrorVectors = 0x60227d00u;
        return ((info & (1u << 11)) != 0u) == ((kErrorVectors & (1u << vector)) != 0u);
    }

    bool reentry_event(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept {
        if (!io.vmcs_read || !io.vmcs_write)
            return false;
        uint64_t vectoring = 0, err = 0;
        if (!io.vmcs_read(io.ctx, 0x4408u, &vectoring))
            return false;
        ctx.entry.vectoring = vectoring;
        if (!(vectoring & (1u << 31)))
            vectoring = 0;
        if (!event_valid(vectoring))
            return false;
        if ((vectoring & (1u << 11)) && (!io.vmcs_read(io.ctx, 0x440au, &err) || !io.vmcs_write(io.ctx, 0x4018u, err)))
            return false;
        if (event_has_len(vectoring)) {
            uint64_t len = 0;
            if (!io.vmcs_read(io.ctx, 0x440cu, &len) || !len || len > 15u || !io.vmcs_write(io.ctx, 0x401au, len))
                return false;
        }
        return io.vmcs_write(io.ctx, 0x4016u, vectoring);
    }

    bool reflect_host(nested_l1_context &ctx, const vmx_nested_vmcs_io &io) noexcept {
        if (!ctx.l1_mode || !io.batch_exec)
            return false;
        uint64_t cr0 = 0, cr3 = 0, cr4 = 0;
        if (!nvmx_peek(&ctx.vmcs, 0x6c00u, &cr0) || !nvmx_peek(&ctx.vmcs, 0x6c02u, &cr3) ||
            !nvmx_peek(&ctx.vmcs, 0x6c04u, &cr4))
            return false;
        const uint64_t switchable = io.windows_profile ? io.switchable_cr4 : 0u;
        if (cr0 != ctx.l1_mode->cr0 || cr3 != ctx.l1_mode->cr3 || ((cr4 ^ ctx.l1_mode->cr4) & ~switchable)) {
            if (io.on_cr_mismatch)
                io.on_cr_mismatch(io.ctx, cr0, cr3, cr4, ctx.l1_mode->cr0, ctx.l1_mode->cr3, ctx.l1_mode->cr4);
            return false;
        }

        static constexpr uint32_t kFrom[] = {0x4c00u, 0x6c10u, 0x6c12u, 0x6c06u, 0x6c08u,
                                             0x6c0au, 0x6c0cu, 0x6c0eu, 0x6c14u, 0x6c16u};
        static constexpr uint32_t kTo[] = {0x482au, 0x6824u, 0x6826u, 0x680eu, 0x6810u,
                                           0x6814u, 0x6816u, 0x6818u, 0x681cu, 0x681eu};
        nested_vmcs_batch batch{};
        for (unsigned i = 0; i < sizeof(kFrom) / sizeof(kFrom[0]); ++i) {
            uint64_t v = 0;
            if (!nvmx_peek(&ctx.vmcs, kFrom[i], &v) || (i != 0u && !is_canonical(v)) || !batch_add(batch, kTo[i], v))
                return false;
        }
        for (unsigned i = 0; i < 8u; ++i) {
            uint64_t sel = 0;
            if (i != 6u && (!nvmx_peek(&ctx.vmcs, 0xc00u + 2u * (i == 7u ? 6u : i), &sel) || (sel & 7u)))
                return false;
            if ((i == 1u || i == 7u) && !sel)
                return false;
            const uint64_t ar = (i == 1u) ? 0xa09bu : (i == 7u) ? 0x8bu : (sel ? 0xc093u : 0x10000u);
            if (!batch_add(batch, 0x800u + 2u * i, sel) || !batch_add(batch, 0x4814u + 2u * i, ar) ||
                !batch_add(batch, 0x4800u + 2u * i, (i == 7u) ? 103u : UINT32_MAX))
                return false;
            if ((i < 4u || i == 6u) && !batch_add(batch, 0x6806u + 2u * i, 0u))
                return false;
        }
        if (io.windows_profile) {
            uint64_t exit_ctrl = 0, host_ctrl = 0;
            if (!nvmx_peek(&ctx.vmcs, 0x400cu, &exit_ctrl))
                return false;
            if (exit_ctrl & (1u << 12)) {
                if (!nvmx_peek(&ctx.vmcs, 0x2c04u, &host_ctrl) || !gpm_valid_global(host_ctrl))
                    return false;
                if (io.pmu_global_out)
                    *io.pmu_global_out = static_cast<uint32_t>(host_ctrl);
            }
        }
        if (cr4 != ctx.l1_mode->cr4 &&
            (!batch_add(batch, 0x6804u, cr4 | 0x2000u) || !batch_add(batch, 0x6006u, cr4)))
            return false;
        const bool ok = batch_add(batch, 0x4810u, 0xffffu) && batch_add(batch, 0x4812u, 0xffffu) &&
                        batch_add(batch, 0x6820u, 2u) && batch_add(batch, 0x681au, 0x400u) &&
                        batch_add(batch, 0x2802u, 0u) && batch_add(batch, 0x4824u, 0u) &&
                        batch_add(batch, 0x4826u, 0u) && batch_add(batch, 0x6822u, 0u) &&
                        io.batch_exec(io.ctx, &batch, true);
        if (ok)
            ctx.l1_mode->cr4 = cr4;
        return ok;
    }

    bool save_exit(nested_l1_context &ctx, const vmx_nested_vmcs_io &io, const uint32_t *plan_encodings,
                   unsigned plan_count) noexcept {
        if (!io.batch_exec || !io.vmcs_read || !plan_encodings || plan_count > SYLE_VMX_NESTED_MAX_FIELDS)
            return false;
        if (!nvmx_entry_commit(&ctx.vmcs))
            return false;
        nested_vmcs_batch batch{};
        unsigned slots[SYLE_VMX_NESTED_MAX_FIELDS]{};
        unsigned guest_count = 0;
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_encodings[i];
            if (((field >> 10) & 3u) != 2u || field == 0x482eu || field == 0x2804u || field == 0x2806u)
                continue;
            if (!batch_add(batch, field, 0u))
                return false;
            slots[guest_count++] = i;
        }
        static constexpr uint32_t kExitFields[] = {0x4402u, 0x4404u, 0x4408u, 0x440cu, 0x440eu};
        for (uint32_t ef : kExitFields) {
            if (!batch_add(batch, ef, 0u))
                return false;
        }
        if (!io.batch_exec(io.ctx, &batch, false))
            return false;
        for (unsigned i = 0; i < batch.count; ++i) {
            const uint64_t value = batch.entry[i].value;
            if (!nvmx_exit_store(&ctx.vmcs, batch.entry[i].field, value))
                return false;
            if (i < guest_count)
                ctx.cpu.fields[slots[i]] = value;
        }
        const uint64_t vectoring = batch.entry[guest_count + 2u].value;
        uint64_t vector_error = 0;
        if ((vectoring & 0x80000800u) == 0x80000800u &&
            (!io.vmcs_read(io.ctx, 0x440au, &vector_error) || !nvmx_exit_store(&ctx.vmcs, 0x440au, vector_error)))
            return false;
        if (ctx.entry.reason == 0u) {
            const uint64_t info = batch.entry[guest_count + 1u].value;
            uint64_t error = 0;
            if ((info & (1u << 11)) &&
                (!io.vmcs_read(io.ctx, 0x4406u, &error) || !nvmx_exit_store(&ctx.vmcs, 0x4406u, error)))
                return false;
        }
        if (ctx.entry.reason == 1u) {
            if (!nvmx_exit_store(&ctx.vmcs, 0x4402u, 1u) ||
                !nvmx_exit_store(&ctx.vmcs, 0x4404u, 0x80000000u | ctx.entry.interrupt_vector))
                return false;
        }
        if (ctx.entry.reason == 49u) {
            if (!nvmx_exit_store(&ctx.vmcs, 0x4402u, 49u) || !nvmx_exit_store(&ctx.vmcs, 0x2400u, ctx.entry.gpa))
                return false;
        }
        if (ctx.entry.reason == 48u) {
            uint64_t gla = 0;
            if (!nvmx_exit_store(&ctx.vmcs, 0x2400u, ctx.entry.gpa))
                return false;
            if ((ctx.entry.qualification & 128u) &&
                (!io.vmcs_read(io.ctx, 0x640au, &gla) || !nvmx_exit_store(&ctx.vmcs, 0x640au, gla)))
                return false;
        }
        return nvmx_exit_store(&ctx.vmcs, 0x6400u, ctx.entry.qualification) && nvmx_return_from_l2(&ctx.vmcs);
    }

    bool sync_irq_window(nested_l1_context &ctx, const vmx_nested_vmcs_io &io, uint64_t vmcs12_primary,
                         bool want) noexcept {
        if (!io.vmcs_read || !io.vmcs_write)
            return false;
        uint64_t primary = 0;
        if (!io.vmcs_read(io.ctx, 0x4002u, &primary))
            return false;
        const bool need = want || ((vmcs12_primary & (1u << 2)) != 0u);
        const uint64_t target = need ? (primary | (1u << 2)) : (primary & ~(UINT64_C(1) << 2));
        (void)ctx;
        return target == primary || io.vmcs_write(io.ctx, 0x4002u, target);
    }

    bool preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline, uint32_t timer_shift,
                       void *clock_ctx, bool (*sample_tsc)(void *ctx, uint64_t *tsc_out),
                       uint64_t &ticks_out) noexcept {
        uint64_t quantum = windows_profile ? (UINT64_C(1) << 21) : (UINT64_C(1) << 16);
        if (timer_enabled) {
            if (!sample_tsc)
                return false;
            uint64_t now_tsc = 0;
            if (!sample_tsc(clock_ctx, &now_tsc))
                return false;
            if (now_tsc >= timer_deadline) {
                ticks_out = 0;
                return true;
            }
            if (timer_deadline - now_tsc >= 2000u)
                quantum <<= 3;
        }
        ticks_out = quantum >> timer_shift;
        if (!ticks_out)
            ticks_out = 1u;
        return true;
    }

    bool debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) noexcept {
        return reason == 0u || (reason == 28u && (qualification & 15u) == 0u) ||
               (reason == 31u && (msr == 0x486u || msr == 0x487u));
    }

    int cache_intercept_policy(const nvmx &vmcs, uint64_t reason, uint64_t sec) noexcept {
        if (reason != 54u)
            return 0;
        uint64_t primary = 0;
        if (!nvmx_peek(&vmcs, 0x4002u, &primary))
            return -1;
        return ((primary & (UINT64_C(1) << 31)) != 0u && (sec & (UINT64_C(1) << 6)) != 0u) ? 1 : 0;
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_batch_add(struct nested_vmcs_batch *b, uint32_t field, uint64_t value) {
    return b && syle::vmx::batch_add(*b, field, value);
}

bool vmx_nested_event_has_len(uint64_t info) {
    return syle::vmx::event_has_len(info);
}

bool vmx_nested_event_valid(uint64_t info) {
    return syle::vmx::event_valid(info);
}

bool vmx_nested_reentry_event(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io) {
    return ctx && io && syle::vmx::reentry_event(*ctx, *io);
}

bool vmx_nested_reflect_host(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io) {
    return ctx && io && syle::vmx::reflect_host(*ctx, *io);
}

bool vmx_nested_save_exit(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                          const uint32_t *plan_encodings, unsigned plan_count) {
    return ctx && io && syle::vmx::save_exit(*ctx, *io, plan_encodings, plan_count);
}

bool vmx_nested_sync_irq_window(struct nested_l1_context *ctx, const struct vmx_nested_vmcs_io *io,
                                uint64_t vmcs12_primary, bool want) {
    return ctx && io && syle::vmx::sync_irq_window(*ctx, *io, vmcs12_primary, want);
}

bool vmx_nested_preempt_ticks(bool windows_profile, bool timer_enabled, uint64_t timer_deadline,
                              uint32_t timer_shift, void *clock_ctx,
                              bool (*sample_tsc)(void *ctx, uint64_t *tsc_out), uint64_t *ticks_out) {
    return ticks_out && syle::vmx::preempt_ticks(windows_profile, timer_enabled, timer_deadline, timer_shift,
                                                 clock_ctx, sample_tsc, *ticks_out);
}

bool vmx_nested_debug_cr0_exit(uint64_t reason, uint64_t qualification, uint32_t msr) {
    return syle::vmx::debug_cr0_exit(reason, qualification, msr);
}

int vmx_nested_cache_intercept_policy(const struct nvmx *vmcs, uint64_t reason, uint64_t sec) {
    return vmcs ? syle::vmx::cache_intercept_policy(*vmcs, reason, sec) : -1;
}

}  // extern "C"
