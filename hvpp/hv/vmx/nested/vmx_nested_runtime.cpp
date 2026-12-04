#include "vmx_nested_runtime.hpp"

namespace syle::vmx {

    bool nested_emulate_rdtsc(const nvmx &vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                              const vmx_nested_rdtsc_io &io, vmx_nested_rdtsc_result *out) noexcept {
        if (!gpr || !io.rd || !io.wr || !io.sample_tsc)
            return false;
        uint64_t primary = 0, len = 0, rip = 0, flags = 0, cs = 0, cr4 = 0, offset = 0, sample_tsc = 0;
        if (!nvmx_peek(&vmcs12, 0x4002u, &primary) || !io.rd(io.ctx, 0x440cu, &len) || len != 2u ||
            !io.rd(io.ctx, 0x681eu, &rip) || !io.rd(io.ctx, 0x6820u, &flags) || !io.rd(io.ctx, 0x0802u, &cs) ||
            !io.rd(io.ctx, 0x6804u, &cr4) || ((cs & 3u) && (cr4 & 4u)) || !io.sample_tsc(io.ctx, &sample_tsc))
            return false;
        if ((primary & kL2TscOffsetBit) && !nvmx_peek(&vmcs12, 0x2010u, &offset))
            return false;
        const uint64_t value = sample_tsc - tsc_origin + offset;
        if (!io.wr(io.ctx, 0x681eu, rip + len) || !io.wr(io.ctx, 0x6820u, flags & ~UINT64_C(0x10000)))
            return false;
        gpr[0] = static_cast<uint32_t>(value);
        gpr[3] = value >> 32;
        if (out) {
            out->sample_tsc = sample_tsc;
            out->offset = offset;
            out->value = value;
            out->cs = cs;
        }
        return true;
    }

    uint32_t nested_compute_tsc_sequence(const nvmx &vmcs12, uint32_t verified_sequence, bool sequence_valid,
                                         uint64_t vmx_multiplier, uint64_t vmx_offset, uint64_t tsc_origin,
                                         uint64_t host_primary_caps, uint64_t host_secondary_caps,
                                         uint64_t &offset_out) noexcept {
        uint64_t primary = 0, l1_offset = 0;
        if (!sequence_valid || !vmx_multiplier || (host_primary_caps & kL2RdtscExitBit) ||
            !(host_primary_caps & (static_cast<uint64_t>(kL2TscOffsetBit) << 32)) ||
            !(host_secondary_caps & (static_cast<uint64_t>(kL2TscScaleBit) << 32)) ||
            !nvmx_peek(&vmcs12, 0x4002u, &primary) || (primary & kL2RdtscExitBit))
            return 0u;
        if ((primary & kL2TscOffsetBit) && !nvmx_peek(&vmcs12, 0x2010u, &l1_offset))
            return 0u;
        offset_out = vmx_offset - tsc_origin + l1_offset;
        return verified_sequence;
    }

    bool nested_revalidate_tsc_scaling(uint32_t &entry_tsc_sequence, bool sequence_valid, const uint32_t *plan_fields,
                                       unsigned plan_count, uint64_t *cpu_fields, void *ctx,
                                       bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) noexcept {
        if (!entry_tsc_sequence || sequence_valid)
            return true;
        if (!plan_fields || !cpu_fields || !write_field)
            return false;
        const auto updated = [](uint32_t field, uint64_t value) noexcept {
            if (field == 0x4002u)
                return (value & ~static_cast<uint64_t>(kL2TscOffsetBit)) | kL2RdtscExitBit;
            return value & ~static_cast<uint64_t>(kL2TscScaleBit);
        };
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_fields[i];
            if ((field == 0x4002u || field == 0x401eu) && !write_field(ctx, field, updated(field, cpu_fields[i])))
                return false;
        }
        for (unsigned i = 0; i < plan_count; ++i) {
            const uint32_t field = plan_fields[i];
            if (field == 0x4002u || field == 0x401eu)
                cpu_fields[i] = updated(field, cpu_fields[i]);
        }
        entry_tsc_sequence = 0u;
        return true;
    }

}  // namespace syle::vmx

extern "C" bool vmx_nested_emulate_rdtsc(const struct nvmx *vmcs12, uint64_t tsc_origin, uint64_t gpr[15],
                                         const struct vmx_nested_rdtsc_io *io, struct vmx_nested_rdtsc_result *out) {
    return (vmcs12 && io) ? syle::vmx::nested_emulate_rdtsc(*vmcs12, tsc_origin, gpr, *io, out) : false;
}

extern "C" uint32_t vmx_nested_compute_tsc_sequence(const struct nvmx *vmcs12, uint32_t verified_sequence,
                                                    bool sequence_valid, uint64_t vmx_multiplier, uint64_t vmx_offset,
                                                    uint64_t tsc_origin, uint64_t host_primary_caps,
                                                    uint64_t host_secondary_caps, uint64_t *offset_out) {
    if (!vmcs12 || !offset_out)
        return 0u;
    return syle::vmx::nested_compute_tsc_sequence(*vmcs12, verified_sequence, sequence_valid, vmx_multiplier,
                                                  vmx_offset, tsc_origin, host_primary_caps, host_secondary_caps,
                                                  *offset_out);
}

extern "C" bool vmx_nested_revalidate_tsc_scaling(uint32_t *entry_tsc_sequence, bool sequence_valid,
                                                  const uint32_t *plan_fields, unsigned plan_count,
                                                  uint64_t *cpu_fields, void *ctx,
                                                  bool (*write_field)(void *ctx, uint32_t field, uint64_t value)) {
    return entry_tsc_sequence ? syle::vmx::nested_revalidate_tsc_scaling(*entry_tsc_sequence, sequence_valid,
                                                                         plan_fields, plan_count, cpu_fields, ctx,
                                                                         write_field)
                              : false;
}
