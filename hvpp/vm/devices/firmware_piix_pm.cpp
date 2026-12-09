#include "../../hv/abi/hw_field.h"
extern "C" {
#include "../../../hv/arch/x86/vmx/io_instruction.h"
#include "firmware_piix_pm.h"
#include "../../../hv/firmware_cpuhp_absent.h"
#include "../../../hv/firmware_port92.h"
}

namespace {

    constexpr bool canonical(uint64_t x) noexcept {
        return (x >> 47) == 0u || (x >> 47) == 0x1ffffu;
    }

    bool access(fpp_state *s, uint64_t q, uint64_t *rax, uint64_t epoch, uint64_t ref) noexcept {
        const unsigned size = q & 7u;
        const unsigned w = (size == 0u) ? 1u : (size == 1u) ? 2u : (size == 3u) ? 4u : 0u;
        const unsigned port = (q >> 16) & 0xffffu;
        const bool input = (q & 8u) != 0u;
        if (!w)
            return false;
        if (s->absent_dword_port && port == s->absent_dword_port && input && w == 4u) {
            *rax = UINT32_MAX;
            return true;
        }
        if (port == 0x92u)
            return fp92_io(static_cast<uint16_t>(port), w, input, rax);
        if (port == 0xaf00u || port == 0xaf05u)
            return fcha_io(static_cast<uint16_t>(port), w, input, rax);
        if ((s->pm.features.sci_control && port == 0xb004u) ||
            (s->pm.features.timer_irq && port >= 0xb000u && port < 0xb004u)) {
            uint32_t value = static_cast<uint16_t>(*rax);
            if (!fpm_io(&s->pm, epoch, ref, port, w, input, &value))
                return false;
            if (input) {
                const uint64_t mask = (w == 1u) ? 0xffu : 0xffffu;
                *rax = (*rax & ~mask) | value;
            }
            return true;
        }
        if (port == 0xb008u) {
            uint32_t value = static_cast<uint32_t>(*rax);
            if (!fpm_io(&s->pm, epoch, ref, port, w, input, &value))
                return false;
            *rax = value;
            return true;
        }
        const uint32_t address = s->pci.address;
        if (port >= 0xcfcu && port <= 0xcffu && (address & 0x80000000u) && (address & 0x00ffff00u) == 0x00000b00u) {
            if ((port & (w - 1u)) || w > 0xd00u - port)
                return false;
            const unsigned off = (address & 0xfcu) + (port - 0xcfcu);
            uint32_t value = static_cast<uint32_t>(*rax);
            if (w < 4u)
                value &= (1u << (w * 8u)) - 1u;
            if (!fpm_config(&s->pm, off, w, !input, &value))
                return false;
            if (input) {
                const uint64_t mask = (w == 4u) ? UINT64_C(0xffffffff) : (UINT64_C(1) << (w * 8u)) - 1u;
                *rax = (w == 4u) ? value : ((*rax & ~mask) | value);
            }
            return true;
        }
        return fpi_exit(&s->pci, q, rax);
    }

}  // namespace

extern "C" {

bool fpp_init_features(struct fpp_state *s, uint64_t e, uint64_t r, uint64_t gap, const struct fpp_features *f) {
    if (!s || s->failed || s->pm.ready || !f)
        return false;
    if (!fpm_init_features(&s->pm, e, r, gap, &f->pm))
        return false;
    s->pci.address = 0u;
    s->absent_dword_port = f->absent_dword_port;
    return true;
}

bool fpp_init(struct fpp_state *s, uint64_t e, uint64_t r, uint64_t gap) {
    const fpp_features features{};
    return fpp_init_features(s, e, r, gap, &features);
}

bool fpp_io(struct fpp_state *s, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t q, unsigned len, uint64_t epoch,
            uint64_t ref, const uint8_t *instruction, unsigned available, bool exclusive, void *ctx,
            bool (*wr)(void *, uint32_t, uint64_t)) {
    if (!s)
        return false;
    if (s->busy) {
        s->failed = true;
        return false;
    }
    if (s->failed || !exclusive)
        return false;
    if (!fpm_sample(&s->pm, epoch, ref)) {
        s->failed = true;
        return false;
    }
    if (!vmx_scalar_io_encoding(q, len, instruction, available) || !g || !wr || cpl || (q & ~UINT64_C(0xffff004b)) ||
        !canonical(rip) || rip > UINT64_MAX - len || !canonical(rip + len) ||
        ((q & 64u) ? (len != ((q & 7u) == 1u ? 3u : 2u) || ((q >> 16) & 0xffffu) > 255u)
                   : (len != ((q & 7u) == 1u ? 2u : 1u) || static_cast<uint16_t>(g[3]) != static_cast<uint16_t>(q >> 16)))) {
        s->failed = true;
        return false;
    }
    fpp_state next = *s;
    uint64_t value = g[0];
    if (!access(&next, q, &value, epoch, ref)) {
        s->failed = true;
        return false;
    }
    s->busy = true;
    if (!wr(ctx, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + len) || s->failed || !s->busy) {
        s->failed = true;
        s->busy = false;
        return false;
    }
    *s = next;
    g[0] = value;
    return true;
}

}  // extern "C"
