#include "virq.hpp"
#include "../../../hv/firmware_irq_receipt.h"
#include "../../../hv/firmware_irq_native_evidence.h"
#include "../../../hv/firmware_preemption_resume.h"

namespace syle {

    void virq::handle_lapic_eoi(void *ctx, uint32_t cpu_id, uint8_t vec, bool level) noexcept {
        if (!ctx || !level)
            return;
        static_cast<virq *>(ctx)->propagate_level_eoi(cpu_id, vec);
    }

    void virq::propagate_level_eoi(uint32_t cpu_id, uint8_t vec) noexcept {
        if (!has_cpu(cpu_id))
            return;
        for (uint32_t i = 0; i < max_gsis; ++i) {
            auto &r = _gsis[i];
            if (!r.level || !r.remote_irr || r.dst_cpu != cpu_id || r.vec != vec)
                continue;
            r.remote_irr = false;
            if (r.asserted && !r.masked) {
                if (_lapics[r.dst_cpu].inject(r.vec, vlapic::mode_fixed_level))
                    r.remote_irr = true;
            }
        }
    }

    bool virq::configure_gsi(uint32_t gsi, uint8_t vec, uint32_t dst_cpu, bool level, bool masked) noexcept {
        if (gsi >= max_gsis || !has_cpu(dst_cpu))
            return false;
        if (!masked && vec < 16u)
            return false;
        auto &r = _gsis[gsi];
        if (r.remote_irr && (r.vec != vec || r.dst_cpu != dst_cpu || r.level != level))
            return false;
        _lapics[dst_cpu].bind_eoi(&virq::handle_lapic_eoi, this);
        r.vec = vec;
        r.dst_cpu = dst_cpu;
        r.level = level;
        r.masked = masked;
        if (!r.level)
            r.remote_irr = false;
        if (r.level && !r.masked && r.asserted && !r.remote_irr) {
            if (_lapics[r.dst_cpu].inject(r.vec, vlapic::mode_fixed_level))
                r.remote_irr = true;
        }
        return true;
    }

    void virq::set_gsi(uint32_t gsi, bool lvl) noexcept {
        if (gsi >= max_gsis)
            return;
        auto &r = _gsis[gsi];
        const bool prev = r.asserted;
        r.asserted = lvl;
        if (r.masked || !has_cpu(r.dst_cpu) || r.vec < 16u)
            return;
        if (!r.level) {
            if (!prev && lvl)
                (void)_lapics[r.dst_cpu].inject(r.vec, vlapic::mode_fixed_edge);
            return;
        }
        if (lvl && !r.remote_irr) {
            if (_lapics[r.dst_cpu].inject(r.vec, vlapic::mode_fixed_level))
                r.remote_irr = true;
        }
    }

    bool virq::send_ipi(uint32_t src, const ipi_req &req) noexcept {
        if (!has_cpu(src))
            return false;
        if (req.mode != vlapic::mode_fixed_edge && req.mode != vlapic::mode_nmi)
            return false;
        if (req.mode == vlapic::mode_fixed_edge && req.vec < 16u)
            return false;
        if (!req.broadcast) {
            if (!has_cpu(req.dst))
                return false;
            return _lapics[req.dst].inject(req.vec, req.mode);
        }
        bool any = false;
        for (uint32_t id = 0; id < max_cpus; ++id) {
            if (id == src || !has_cpu(id))
                continue;
            if (!_lapics[id].can_inject(req.vec, req.mode))
                return false;
            any = true;
        }
        if (!any)
            return false;
        for (uint32_t id = 0; id < max_cpus; ++id) {
            if (id == src || !has_cpu(id))
                continue;
            if (!_lapics[id].inject(req.vec, req.mode))
                return false;
        }
        return true;
    }

    bool virq::next_irq(uint32_t cpu_id, uint8_t &vec) noexcept {
        if (!has_cpu(cpu_id))
            return false;
        return _lapics[cpu_id].pop_irq(vec);
    }

    void virq::eoi(uint32_t cpu_id) noexcept {
        if (!has_cpu(cpu_id))
            return;
        _lapics[cpu_id].bind_eoi(&virq::handle_lapic_eoi, this);
        _lapics[cpu_id].eoi();
    }

    bool virq::poll_timer(uint32_t cpu_id, uint64_t now_ns) noexcept {
        if (!has_cpu(cpu_id))
            return false;
        uint8_t vec = 0;
        if (!_timers[cpu_id].poll(now_ns, vec))
            return false;
        return _lapics[cpu_id].inject(vec, vlapic::mode_fixed_edge);
    }

}  // namespace syle

// --- Folded from firmware_irq_receipt.cpp ---
fir_result fir_classify(const fir_identity *i, const fir_evidence *e) {
    if (!i || !e || !i->domain || !i->vmcs || !i->attempt || i->domain != e->observed.domain ||
        i->vmcs != e->observed.vmcs || i->attempt != e->observed.attempt || e->staged_info != UINT32_C(0x80000020) ||
        e->native_status != 1 || !e->run_reported_exit || !e->host_restored || !e->profile_admitted ||
        (e->vectoring & UINT32_C(0x80000000)) || (e->exit_interruption & UINT32_C(0x80000000)))
        return FIR_UNKNOWN;
    if (e->reason == UINT32_C(0x80000021) || e->reason == UINT32_C(0x80000022))
        return FIR_NO_ENTRY;
    if (e->reason & ~UINT32_C(0xffff))
        return FIR_UNKNOWN;
    switch (e->reason) {
        case 10:
        case 12:
        case 14:
        case 15:
        case 16:
        case 28:
        case 29:
        case 30:
        case 31:
        case 32:
        case 40:
        case 55:
            return FIR_ACCEPTED; /* Instruction exit, after injected event. */
        case 48:
            /* SDM28.2.4: EPT during event delivery reports vectoring-valid. Handler
             * first-instruction fetch is not delivery; nested handlers are possible. */
            return FIR_ACCEPTED;
        case 52:
            /* SDM27.7.4: entry-time expiration exits AFTER event injection, potentially
             * BEFORE the first guest instruction. Do not reinject for zero execution. */
            return FIR_ACCEPTED;
        default:
            return FIR_UNKNOWN; /* Includes external IRQ, exception/NMI, window7. */
    }
}

// --- Folded from firmware_irq_native_evidence.cpp ---
fir_result fine_classify(const fir_identity *i, const fine_outcome *o) {
    if (!i || !o || !o->status_sentinel_set)
        return FIR_UNKNOWN;
    const fir_evidence *e = &o->evidence;
    if (!i->domain || !i->vmcs || !i->attempt || i->domain != e->observed.domain || i->vmcs != e->observed.vmcs ||
        i->attempt != e->observed.attempt || e->staged_info != UINT32_C(0x80000020) || !e->host_restored ||
        !e->profile_admitted)
        return FIR_UNKNOWN;
    if (e->native_status == 0 || e->native_status == 2) {
        /* Definite native no-entry and restored host, not a delivery receipt. */
        return o->run_result == LVS_ENTRY_FAILED && !o->exit_fields_read && !e->run_reported_exit && !e->reason &&
                       !e->vectoring && !e->exit_interruption
                   ? FIR_NO_ENTRY
                   : FIR_UNKNOWN;
    }
    if (e->native_status != 1 || o->run_result != LVS_EXIT || !o->exit_fields_read)
        return FIR_UNKNOWN;
    return fir_classify(i, e);
}

// --- Folded from firmware_preemption_resume.cpp ---
bool fpr_resume(uint64_t reason, uint64_t cs, uint64_t flags, uint64_t blocking, uint64_t pending_debug, uint64_t dr7,
                uint64_t entry_event, uint64_t vectoring) {
    return (flags & 2u) && !(flags & ~UINT64_C(0x3d7fd7)) && reason == 52 && !(cs & 3u) &&
           !(flags & (UINT64_C(1) << 8)) && !blocking && !pending_debug && dr7 == 0x400 && !entry_event && !vectoring;
}
