#include "hpet_runtime.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/retire.h"
}

namespace syle::vm_runtime {

    namespace {

        constexpr unsigned kGprIndices[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};

        struct commit_write_ctx {
            hpet_access_guard *guard;
            void *wr_ctx;
            bool (*wr)(void *, uint32_t, uint64_t);
        };

        bool commit_write_trampoline(void *opaque, uint32_t field, uint64_t value) noexcept {
            auto *cw = static_cast<commit_write_ctx *>(opaque);
            return cw && cw->guard && !cw->guard->failed && cw->guard->busy && cw->wr &&
                   cw->wr(cw->wr_ctx, field, value) && !cw->guard->failed && cw->guard->busy;
        }

    }  // namespace

    bool device_mov_decode_and_validate(bool vmcs_active, const syle_device_mov_exit &e, const uint64_t *g,
                                        guest_mmio_mov &mov, uint64_t base, unsigned max_width,
                                        const syle_device_mov_io &io) noexcept {
        if (!vmcs_active || !g || !io.fetch || !io.validate || e.ds_base || e.es_base || e.ss_base || e.entry_event ||
            e.vectoring || (e.blocking & ~UINT64_C(8)) || e.pending_debug || e.dr7 != 0x400u)
            return false;
        uint64_t regs[16]{};
        for (unsigned i = 0; i < 16u; ++i)
            regs[i] = (i == 4u) ? e.rsp : g[kGprIndices[i]];
        uint8_t bytes[15]{};
        const size_t n = io.fetch(io.ctx, e.rip, bytes);
        if (!guest_mmio_mov_decode(bytes, n, e.rip, regs, &mov))
            return false;
        if ((max_width != 4u && max_width != 8u) || (mov.width != 4u && mov.width != 8u) || mov.width > max_width ||
            (e.physical & (mov.width - 1u)))
            return false;
        return io.validate(io.ctx, mov.linear, mov.width, mov.write, e.reason, e.qualification, e.linear, e.physical,
                           e.vectoring, base);
    }

    bool hpet_pulse(hpet_delivery &d, const syle_hpet_pulse_io &io) noexcept {
        if (d.failed || !d.busy || !io.ioapic_set_irq || !io.pic_pulse3)
            return false;
        if (!io.ioapic_set_irq(io.ctx, 3u, true) || d.failed || !d.busy)
            return false;
        if (!io.ioapic_set_irq(io.ctx, 3u, false) || d.failed || !d.busy)
            return false;
        return io.pic_pulse3(io.ctx) && !d.failed && d.busy;
    }

    bool hpet_commit_native(syle_hpet_native_commit &c, uint64_t value) noexcept {
        if (!c.mov || !c.guard || !c.gpr || !c.wr)
            return false;
        commit_write_ctx cw{c.guard, c.wr_ctx, c.wr};
        if (!c.mov->write && c.mov->reg == 4u && !commit_write_trampoline(&cw, 0x681cu, value))
            return false;
        if (!vmx_retire(c.rflags, c.blocking, c.mov->next_rip, &c.guard->failed, &c.guard->busy, &cw,
                        commit_write_trampoline))
            return false;
        if (!c.mov->write && c.mov->reg != 4u)
            c.gpr[kGprIndices[c.mov->reg]] = value;
        return true;
    }

    bool hpet_commit_nested(syle_hpet_nested_commit &c, uint64_t value) noexcept {
        if (!c.mov || !c.guard || !c.gpr || !c.wr || !c.reentry_event ||
            c.guard->failed || !c.guard->busy || (!c.mov->write && c.mov->reg >= 16u))
            return false;
        commit_write_ctx cw{c.guard, c.wr_ctx, c.wr};
        if (!c.mov->write && c.mov->reg == 4u && !commit_write_trampoline(&cw, 0x681cu, value))
            return false;
        if (!vmx_retire(c.rflags, c.blocking, c.mov->next_rip, &c.guard->failed, &c.guard->busy, &cw,
                        commit_write_trampoline) ||
            !c.reentry_event(c.reentry_ctx) || c.guard->failed || !c.guard->busy)
            return false;
        if (!c.mov->write && c.mov->reg != 4u)
            c.gpr[kGprIndices[c.mov->reg]] = value;
        return true;
    }

}  // namespace syle::vm_runtime

extern "C" bool syle_device_mov_decode_and_validate(bool vmcs_active, const struct syle_device_mov_exit *e,
                                                    const uint64_t *g, struct guest_mmio_mov *mov, uint64_t base,
                                                    unsigned max_width, const struct syle_device_mov_io *io) {
    return (e && mov && io) ? syle::vm_runtime::device_mov_decode_and_validate(vmcs_active, *e, g, *mov, base, max_width, *io)
                            : false;
}

extern "C" bool syle_hpet_pulse(struct hpet_delivery *d, const struct syle_hpet_pulse_io *io) {
    return (d && io) ? syle::vm_runtime::hpet_pulse(*d, *io) : false;
}

extern "C" bool syle_hpet_commit_native(void *context, uint64_t value) {
    return context ? syle::vm_runtime::hpet_commit_native(*static_cast<syle_hpet_native_commit *>(context), value) : false;
}

extern "C" bool syle_hpet_commit_nested(void *context, uint64_t value) {
    return context ? syle::vm_runtime::hpet_commit_nested(*static_cast<syle_hpet_nested_commit *>(context), value) : false;
}
