#ifndef SYLE_VM_IRQ_APIC_AD_COMMON_HPP
#define SYLE_VM_IRQ_APIC_AD_COMMON_HPP

#include <cstdint>

#include "../../../hv/firmware_mmio_memory.h"

namespace syle::irq_detail {

    inline constexpr unsigned kRegsMap[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};

    inline constexpr uint64_t little(const uint8_t *p) noexcept {
        uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(p[i]) << (i * 8);
        return v;
    }

    template <typename Entry, bool RequireAccessedOnData>
    inline bool walk_apic_pt(const fmm_memory *m, uint64_t va, Entry *out, unsigned *count, bool data) noexcept {
        uint64_t table = m->cr3 & UINT64_C(0xfffff000);
        *count = 0;
        for (unsigned level = 0; level < 4; ++level) {
            if (table > FWM_RAM_SIZE - 4096)
                return false;
            const uint64_t token = m->memory->ram[table / 4096];
            if (!fwm_owned_page(m->memory, token))
                return false;
            for (unsigned i = 0; i < level; ++i)
                if (token == out[i].token)
                    return false;
            const uint64_t address = table + ((va >> (39 - 9 * level)) & 511u) * 8;
            uint8_t bytes[8]{};
            if (!fwm_read_ram(m->memory, address, bytes, 8))
                return false;
            const uint64_t value = little(bytes);
            out[(*count)++] = Entry{address, value, token};
            if constexpr (RequireAccessedOnData) {
                if ((value & 0x21u) != 0x21u || (value & UINT64_C(0xffffffff00000000)) ||
                    ((value & 128u) && level < 2))
                    return false;
                if (data && ((value & 0x27u) != 0x23u))
                    return false;
            } else {
                if ((value & (data ? 1u : 0x21u)) != (data ? 1u : 0x21u) ||
                    (value & UINT64_C(0xffffffff00000000)) || ((value & 128u) && level < 2))
                    return false;
                if (data && level < 2 && ((value & 0x27u) != 0x23u))
                    return false;
                if (data && level == 2 && ((value & 0x47u) != 3u))
                    return false;
            }
            if (level == 3 || ((value & 128u) && level == 2)) {
                if (level == 2 && (value & UINT64_C(0x1fe000)))
                    return false;
                return !data || level == 2;
            }
            table = value & UINT64_C(0xfffff000);
        }
        return false;
    }

    inline bool ram_pointer(firmware_memory *f, uint64_t gpa, uint64_t **pointer, uint64_t *token) noexcept {
        if (!f || !f->prepared || f->quarantined || !f->owner.map || gpa >= FWM_RAM_SIZE || (gpa & 7u) ||
            f->eptp != (f->tables[0] | 0x1eu))
            return false;
        const uint64_t t = f->ram[gpa / 4096];
        if (!fwm_owned_page(f, t))
            return false;
        for (unsigned i = 0; i < FWM_RAM_PAGES; ++i)
            if (i != gpa / 4096 && f->ram[i] == t)
                return false;
        for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i)
            if (f->flash[i] == t)
                return false;
        for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i)
            if (f->tables[i] == t)
                return false;
        const unsigned slots[4] = {0, 1, 2, 4 + static_cast<unsigned>(gpa >> 21)};
        static constexpr unsigned shift[4] = {39, 30, 21, 12};
        for (unsigned level = 0; level < 4; ++level) {
            const uint64_t pa = f->tables[slots[level]];
            if (!fwm_owned_page(f, pa))
                return false;
            for (unsigned i = 0; i < level; ++i)
                if (pa == f->tables[slots[i]])
                    return false;
            const auto *p = static_cast<const uint8_t *>(f->owner.map(f->owner.context, pa));
            if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
                return false;
            const uint64_t value = little(p + ((gpa >> shift[level]) & 511u) * 8);
            if (value != (level == 3 ? (t | 7u | fwm_leaf_type(f, gpa)) : (f->tables[slots[level + 1]] | 7u)))
                return false;
        }
        auto *p = static_cast<uint8_t *>(f->owner.map(f->owner.context, t));
        if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
            return false;
        *pointer = reinterpret_cast<uint64_t *>(p + (gpa & 4095u));
        *token = t;
        return true;
    }

    inline bool source_token(const firmware_memory *f, uint64_t gpa, uint64_t *out) noexcept {
        if (gpa < FWM_RAM_SIZE) {
            *out = f->ram[gpa / 4096];
        } else {
            if (!fwl_contains(&f->layout.code, gpa, 1) || gpa < f->layout.vars.base)
                return false;
            const uint64_t i = (gpa - f->layout.vars.base) / 4096;
            if (i >= f->flash_pages || i >= FWM_FLASH_PAGES)
                return false;
            *out = f->flash[i];
        }
        return fwm_owned_page(f, *out);
    }

    inline bool hole(firmware_memory *f) noexcept {
        if (!f || !f->prepared || f->quarantined || !f->owner.map || f->eptp != (f->tables[0] | 0x1eu))
            return false;
        static constexpr unsigned slots[3] = {0, 1, 3};
        static constexpr unsigned indices[3] = {0, 3, 503};
        for (unsigned level = 0; level < 3; ++level) {
            const uint64_t token = f->tables[slots[level]];
            if (!fwm_owned_page(f, token))
                return false;
            const auto *p = static_cast<const uint8_t *>(f->owner.map(f->owner.context, token));
            if (!p || (reinterpret_cast<uintptr_t>(p) & 4095u))
                return false;
            if (little(p + indices[level] * 8) != (level == 2 ? UINT64_C(0) : (f->tables[slots[level + 1]] | 7u)))
                return false;
        }
        return true;
    }

}  // namespace syle::irq_detail

#endif /* SYLE_VM_IRQ_APIC_AD_COMMON_HPP */
