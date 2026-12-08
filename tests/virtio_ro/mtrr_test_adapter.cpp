#include "../../hvpp/hv/vmx/mtrr_memory.hpp"

extern "C" {
#include "../../hv/vmx_memory.h"
}

extern "C" int vmx_memory_snapshot_region_wb(const struct vmx_memory_snapshot *s, uint64_t physical) {
    if (!s)
        return 0;
    syle::vmx::mtrr_snapshot snap{};
    snap.physical_bits = s->physical_bits;
    snap.cpu_mtrr = s->cpu_mtrr;
    snap.cpu_pat = s->cpu_pat;
    snap.cap = s->cap;
    snap.def_type = s->def_type;
    snap.pat = s->pat;
    snap.cr0 = s->cr0;
    for (unsigned i = 0; i < 11u; ++i)
        snap.fixed[i] = s->fixed[i];
    for (unsigned i = 0; i < syle::vmx::mtrr_snapshot::max_variable; ++i) {
        snap.variable[i].base = s->variable[i].base;
        snap.variable[i].mask = s->variable[i].mask;
    }
    return snap.is_wb_page(physical) ? 1 : 0;
}
