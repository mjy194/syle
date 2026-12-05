#include "l1_latency_monitor.hpp"

namespace syle::vm_runtime {

    void record_l1_latency_slot(l1_latency &t, bool entering, bool runnable, uint64_t now) noexcept {
        if (!t.active)
            return;
        if (entering) {
            if (t.runnable && now >= t.last_slot_end) {
                const uint64_t delay = now - t.last_slot_end;
                t.wait += delay;
                if (delay > t.wait_max)
                    t.wait_max = delay;
            }
            ++t.slots;
        } else {
            t.last_slot_end = now;
            t.runnable = runnable;
        }
    }

    bool handle_l1_latency_cpuid(l1_latency &t, unsigned id, uint32_t leaf, uint32_t sub, bool handoff_ready,
                                 uint64_t sample_tsc, syle_l1_latency_cpuid_regs &out) noexcept {
        if (leaf != SYLE_L1_LATENCY_CPUID || (sub != 1u && sub != 2u) || !handoff_ready)
            return false;
        if (sub == 1u) {
            t = l1_latency{};
            t.begin = sample_tsc;
            t.active = true;
        } else if (t.active) {
            t.end = sample_tsc;
            t.active = false;
        }
        out = {SYLE_L1_LATENCY_CPUID, static_cast<uint32_t>(sample_tsc),
               static_cast<uint32_t>(sample_tsc >> 32), id};
        return true;
    }

}  // namespace syle::vm_runtime

extern "C" void syle_l1_latency_slot(struct l1_latency *t, bool entering, bool runnable, uint64_t now) {
    if (t)
        syle::vm_runtime::record_l1_latency_slot(*t, entering, runnable, now);
}

extern "C" bool syle_l1_latency_cpuid(struct l1_latency *t, unsigned id, uint32_t leaf, uint32_t sub,
                                      bool handoff_ready, uint64_t sample_tsc,
                                      struct syle_l1_latency_cpuid_regs *out) {
    if (!t || !out)
        return false;
    return syle::vm_runtime::handle_l1_latency_cpuid(*t, id, leaf, sub, handoff_ready, sample_tsc, *out);
}
