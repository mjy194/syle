#include "hvcpu.hpp"

#include "abi/cpu_abi.h"
#include "abi/cpu_exit.h"
#include "abi/msr_list.h"
#include "vmx/cpu_native.h"

extern "C" const uint32_t lvs_msr_ids[LVS_MSR_COUNT] = {
    0xc0000081u, 0xc0000082u, 0xc0000083u, 0xc0000084u, 0xc0000102u, 0xc0000103u,
};

namespace {
    constexpr unsigned gpr_index[16] = {0, 2, 3, 1, 0, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
}  // namespace

extern "C" bool syle_lvn_context_ready(const struct lvn_context *n) {
    return n && n->enabled && n->resume <= 1;
}

extern "C" void syle_lvn_native_ptrs(struct lvn_context *n, uint64_t **gpr_out, uint32_t **resume_out) {
    if (gpr_out)
        *gpr_out = n ? n->gpr : nullptr;
    if (resume_out)
        *resume_out = n ? &n->resume : nullptr;
}

extern "C" bool syle_lvn_has_osxsave(const struct lvn_context *n) {
    return n && (n->extra_cr4 & (1u << 18)) != 0u;
}

extern "C" bool syle_lvn_read_reg(const struct lvn_context *n, enum cpu_register reg, uint64_t *out) {
    if (!n || !out)
        return false;
    if (reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) {
        *out = n->gpr[gpr_index[reg]];
        return true;
    }
    if (reg == CPU_CR2) {
        *out = n->cr2;
        return true;
    }
    if (reg == CPU_DR6) {
        *out = n->guest_dr6;
        return true;
    }
    if (reg == CPU_XCR0) {
        if (!(n->extra_cr4 & (1u << 18)))
            return false;
        *out = n->guest_xcr0;
        return true;
    }
    if (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING) {
        const auto &pmu = n->pmu;
        if (reg <= CPU_PMC1)
            *out = pmu.counter[reg - CPU_PMC0];
        else if (reg <= CPU_PERFEVTSEL1)
            *out = pmu.select[reg - CPU_PERFEVTSEL0];
        else if (reg == CPU_PERF_GLOBAL_CTRL)
            *out = pmu.global;
        else if (reg == CPU_PERF_GLOBAL_STATUS)
            *out = pmu.status;
        else
            *out = pmu.pmi;
        return true;
    }
    return false;
}

extern "C" bool syle_lvn_write_reg(struct lvn_context *n, enum cpu_register reg, uint64_t value) {
    if (!n)
        return false;
    if (reg >= CPU_RAX && reg <= CPU_R15 && reg != CPU_RSP) {
        n->gpr[gpr_index[reg]] = value;
        return true;
    }
    if (reg == CPU_CR2) {
        n->cr2 = value;
        return true;
    }
    if (reg == CPU_DR6) {
        n->guest_dr6 = value;
        return true;
    }
    if (reg == CPU_XCR0) {
        if (!(n->extra_cr4 & (1u << 18)))
            return false;
        n->guest_xcr0 = static_cast<uint32_t>(value);
        n->guest_xcr0_dirty = false;
        return true;
    }
    if (reg >= CPU_PMC0 && reg <= CPU_PERF_PMI_PENDING) {
        auto &pmu = n->pmu;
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
    return false;
}

extern "C" void syle_lvn_invalidate_exit(struct lvn_context *n) {
    if (n)
        n->exit = {};
}

extern "C" bool syle_lvn_read_exit(const struct lvn_context *n, struct cpu_exit_snapshot *out) {
    if (!n || !out || !(n->exit.valid & CPU_EXIT_BASIC))
        return false;
    *out = n->exit;
    return true;
}

extern "C" bool syle_lvn_peek_xcr0_dirty(const void *raw, uint64_t *out_xcr0) {
    const auto *n = static_cast<const lvn_context *>(raw);
    if (!n || !out_xcr0 || !n->guest_xcr0_dirty)
        return false;
    if ((n->extra_cr4 & (1u << 18)) && (n->guest_xcr0 == 1u || n->guest_xcr0 == 3u)) {
        *out_xcr0 = n->guest_xcr0;
        return true;
    }
    return false;
}

extern "C" void syle_lvn_clear_xcr0_dirty(void *raw) {
    auto *n = static_cast<lvn_context *>(raw);
    if (n)
        n->guest_xcr0_dirty = false;
}

extern "C" void syle_lvn_mirror_xcr0(void *raw, uint64_t xcr0) {
    auto *n = static_cast<lvn_context *>(raw);
    if (!n)
        return;
    if (n->extra_cr4 & (1u << 18))
        n->guest_xcr0 = static_cast<uint32_t>(xcr0);
    n->guest_xcr0_dirty = false;
}
