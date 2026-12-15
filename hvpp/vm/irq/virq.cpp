#include "virq.hpp"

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
