#include "ap_runtime.hpp"

extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
}

namespace syle::vm_runtime {

bool ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t &imcr_index, uint8_t &imcr,
                void *ctx, size_t (*io_fetch)(void *ctx, uint64_t rip, uint8_t bytes[15]),
                bool (*vmwrite)(void *ctx, uint32_t field, uint64_t value)) noexcept {
    if (!io_fetch || !vmwrite) {
        return false;
    }
    uint8_t bytes[15]{};
    const size_t n = io_fetch(ctx, rip, bytes);
    const unsigned port = static_cast<unsigned>(qualification >> 16);
    if ((qualification & 7u) || !vmx_scalar_io_encoding(qualification, len, bytes, n) ||
        (!(qualification & 64u) && static_cast<uint16_t>(g[3]) != port)) {
        return false;
    }
    if (port == 0x22u && (qualification & 8u)) {
        return false;
    }
    if (port == 0x23u && imcr_index != 0x70u) {
        return false;
    }
    if (!vmwrite(ctx, 0x681e, rip + len)) {
        return false;
    }
    if (port == 0x22u) {
        imcr_index = static_cast<uint8_t>(g[0]);
    } else if (qualification & 8u) {
        g[0] = (g[0] & ~UINT64_C(255)) | imcr;
    } else {
        imcr = static_cast<uint8_t>(g[0] & 1u);
    }
    return true;
}

void ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                     fcp_result &r) noexcept {
    if (advertise_topology) {
        if (leaf == 0x80000007u) {
            r.d |= 1u << 8;
        }
        if (leaf == 0x0bu) {
            const unsigned shift = vcpu_count > 1u ? static_cast<unsigned>(32 - __builtin_clz(vcpu_count - 1u)) : 0u;
            r = fcp_result{0, 0, sub & 255u, id};
            if (!sub) {
                r = fcp_result{0, 1, 0x100u, id};
            }
            if (sub == 1u) {
                r = fcp_result{shift, vcpu_count, 0x201u, id};
            }
            return;
        }
    }
    if (leaf == 0x15u || (leaf > 0x15u && leaf < 0x80000000u) || leaf > 0x80000008u) {
        r = fcp_result{10, 1, 100000000, 0};
    }
    if (leaf == 1u) {
        r.b = (r.b & 0xffffu) | (vcpu_count << 16) | (id << 24);
        r.d |= 1u << 28;
    }
}

bool ap_clock_read_exit(uint64_t reason, void *ctx,
                        bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
    if (!vmread) {
        return false;
    }
    uint64_t flags = 0, gpa = 0, q = 0;
    return vmread(ctx, 0x6820, &flags) && !(flags & 0x200u) &&
           (reason == 16u ||
            (reason == 48u && vmread(ctx, 0x2400, &gpa) && gpa == 0xfed000f0u && vmread(ctx, 0x6400, &q) &&
             (q & 7u) == 1u));
}

bool ap_nested_register_exit(uint64_t reason, void *ctx,
                             bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
    if (!vmread) {
        return false;
    }
    uint64_t info = 0, flags = 0;
    return (reason == 23u || reason == 25u) && vmread(ctx, 0x440e, &info) && (info & (1u << 10)) &&
           vmread(ctx, 0x6820, &flags) && !(flags & 0x200u);
}

}  // namespace syle::vm_runtime

extern "C" {

bool syle_ap_imcr_io(uint64_t g[15], uint64_t rip, uint64_t qualification, unsigned len, uint8_t *imcr_index,
                     uint8_t *imcr, void *ctx, size_t (*io_fetch)(void *, uint64_t, uint8_t[15]),
                     bool (*vmwrite)(void *, uint32_t, uint64_t)) {
    return g && imcr_index && imcr &&
           syle::vm_runtime::ap_imcr_io(g, rip, qualification, len, *imcr_index, *imcr, ctx, io_fetch, vmwrite);
}

void syle_ap_cpu_identity(uint32_t leaf, uint32_t sub, unsigned id, unsigned vcpu_count, bool advertise_topology,
                          struct fcp_result *r) {
    if (r) {
        syle::vm_runtime::ap_cpu_identity(leaf, sub, id, vcpu_count, advertise_topology, *r);
    }
}

bool syle_ap_clock_read_exit(uint64_t reason, void *ctx, bool (*vmread)(void *, uint32_t, uint64_t *)) {
    return syle::vm_runtime::ap_clock_read_exit(reason, ctx, vmread);
}

bool syle_ap_nested_register_exit(uint64_t reason, void *ctx, bool (*vmread)(void *, uint32_t, uint64_t *)) {
    return syle::vm_runtime::ap_nested_register_exit(reason, ctx, vmread);
}

}  // extern "C"
