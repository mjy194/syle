#include "mtrr_memory.hpp"
#include "../abi/page_allocator.h"

namespace syle::vmx {

    namespace {

        [[nodiscard]] constexpr bool valid_memory_type(unsigned type) noexcept {
            return type == 0u || type == 1u || type == 4u || type == 5u || type == 6u;
        }

#ifndef SYLE_MTRR_POLICY_ONLY
        [[nodiscard]] uint64_t read_msr(uint32_t msr) noexcept {
            uint32_t lo = 0;
            uint32_t hi = 0;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }
#endif

    }  // namespace

    bool mtrr_snapshot::is_wb_page(uint64_t physical) const noexcept {
        if (!cpu_mtrr || !cpu_pat || physical_bits < 32u || physical_bits > 52u || (physical & 4095u))
            return false;
        const uint64_t limit = uint64_t{1} << physical_bits;
        if (physical >= limit || (cr0 & (uint64_t{3} << 29)))  // NW / CD
            return false;
        // Paging uses PAT slot 0 for WB allocator RAM; reject non-WB slot 0 or malformed def_type.
        if ((pat & 255u) != 6u || !(def_type & (uint64_t{1} << 11)) ||
            (def_type & ~uint64_t{0xcff}) || !valid_memory_type(static_cast<unsigned>(def_type & 255u)))
            return false;
        if ((def_type & (uint64_t{1} << 10)) && !(cap & (uint64_t{1} << 8)))
            return false;

        const uint64_t address_mask = (limit - 1u) & ~uint64_t{4095};
        unsigned matched = 0u;
        const unsigned var_count = static_cast<unsigned>(cap & 255u);
        for (unsigned i = 0; i < var_count; ++i) {
            const uint64_t b = variable[i].base;
            const uint64_t m = variable[i].mask;
            if (!(m & (uint64_t{1} << 11)))
                continue;
            if ((b & ~(address_mask | 255u)) || (m & ~(address_mask | uint64_t{0x800})) ||
                !valid_memory_type(static_cast<unsigned>(b & 255u)))
                return false;
            const uint64_t mask = m & address_mask;
            const uint64_t size = ((~mask) & (limit - 1u)) + 1u;
            if (!size || (size & (size - 1u)) || ((b & address_mask) & (size - 1u)))
                return false;
            if ((physical & mask) == (b & address_mask)) {
                // Any matching non-WB type makes the effective type non-WB or undefined.
                if ((b & 255u) != 6u)
                    matched |= 2u;
                else
                    matched |= 1u;
            }
        }

        if (physical < uint64_t{0x100000} && (def_type & (uint64_t{1} << 10))) {
            unsigned reg = 0;
            unsigned byte = 0;
            if (physical < uint64_t{0x80000}) {
                reg = 0u;
                byte = static_cast<unsigned>(physical >> 16);
            } else if (physical < uint64_t{0xc0000}) {
                reg = 1u + static_cast<unsigned>((physical - uint64_t{0x80000}) >> 17);
                byte = static_cast<unsigned>((physical >> 14) & 7u);
            } else {
                reg = 3u + static_cast<unsigned>((physical - uint64_t{0xc0000}) >> 15);
                byte = static_cast<unsigned>((physical >> 12) & 7u);
            }
            return ((fixed[reg] >> (byte * 8u)) & 255u) == 6u;
        }
        return matched ? matched == 1u : (def_type & 255u) == 6u;
    }

#ifndef SYLE_MTRR_POLICY_ONLY
    bool mtrr_snapshot::capture(mtrr_snapshot &out) noexcept {
        out = {};
        uint32_t a = 0, b = 0, c = 0, d = 0;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
        out.cpu_mtrr = (d & (1u << 12)) ? 1u : 0u;
        out.cpu_pat = (d & (1u << 16)) ? 1u : 0u;
        if (!out.cpu_mtrr || !out.cpu_pat)
            return false;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0u));
        if (a < 0x80000008u)
            return false;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000008u), "c"(0u));
        out.physical_bits = a & 255u;
        __asm__ volatile("mov %%cr0,%0" : "=r"(out.cr0));
        out.cap = read_msr(0xfe);
        out.def_type = read_msr(0x2ff);
        out.pat = read_msr(0x277);
        const unsigned var_count = static_cast<unsigned>(out.cap & 255u);
        for (unsigned i = 0; i < var_count; ++i) {
            out.variable[i].base = read_msr(0x200u + i * 2u);
            out.variable[i].mask = read_msr(0x201u + i * 2u);
        }
        if ((out.cap & (uint64_t{1} << 8)) && (out.def_type & (uint64_t{1} << 10))) {
            out.fixed[0] = read_msr(0x250);
            out.fixed[1] = read_msr(0x258);
            out.fixed[2] = read_msr(0x259);
            for (unsigned i = 0; i < 8u; ++i)
                out.fixed[i + 3u] = read_msr(0x268u + i);
        }
        return true;
    }

    bool mtrr_snapshot::is_current_wb_page(uint64_t physical) noexcept {
        mtrr_snapshot s{};
        return capture(s) && s.is_wb_page(physical);
    }
#endif

}  // namespace syle::vmx

#ifndef SYLE_VMX_PROBE_POLICY_ONLY
namespace {
    constinit syle::vmx::mtrr_snapshot g_host_wb_snapshot{};
}

extern "C" bool syle_hv_capture_wb_map(void) {
    return syle::vmx::mtrr_snapshot::capture(g_host_wb_snapshot);
}

extern "C" bool syle_hv_page_is_wb(uint64_t physical) {
    return g_host_wb_snapshot.is_wb_page(physical);
}
#endif
