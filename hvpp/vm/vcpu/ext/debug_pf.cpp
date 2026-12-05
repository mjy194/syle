#include "debug_pf.h"

#include "../../../../hv/core/firmware_vcpu.h"

bool syle_debug_pf_exit(unsigned id, firmware_vcpu_execution *cpu, uint64_t address, const syle_debug_pf_ops *ops) {
    if (cpu->debug_pf.busy) {
        cpu->debug_pf.failed = true;
        return false;
    }
    if (cpu->debug_pf.failed || cpu->debug_pf.pending || cpu->gp.pending || cpu->gp.failed || cpu->gp.busy)
        return false;
    uint64_t info, error, vector, event, cs, flags;
    const auto read = ops->read;
    if (!read(0x4404, &info) || info != 0x80000b0e || !read(0x4406, &error) || error > UINT32_MAX ||
        !read(0x4408, &vector) || (vector & (1u << 31)) || !read(0x4016, &event) || (event & (1u << 31)) ||
        !read(0x0802, &cs) || !read(0x6820, &flags))
        return false;
    if (ops->armed() && !address && !(cs & 3) && !(error & 0x16))
        ops->stop(id, cpu, address, error);
    if (!vcpu_debug_pf_stage(&cpu->debug_pf, flags, static_cast<uint32_t>(error), nullptr, ops->write))
        return false;
    cpu->native.cr2 = address;
    return true;
}
