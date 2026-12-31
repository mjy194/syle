#include "pc_board.hpp"

#include "bus.hpp"
#include "devices/fw_devs.hpp"

namespace syle {

    namespace {

        constexpr bool page_aligned(uint64_t v) noexcept {
            return (v & (pc_board::kPageSize - 1u)) == 0;
        }

        constexpr bool range_ok(uint64_t base, uint64_t size) noexcept {
            return size > 0 && base <= UINT64_MAX - (size - 1u);
        }

    }  // namespace

    bool pc_board::compute_layout(const pc_board_spec &spec, pc_mem_layout &out) noexcept {
        out = {};
        if (!spec.ram_sz || !page_aligned(spec.ram_sz))
            return false;
        if (!page_aligned(spec.mmio_base) || !page_aligned(spec.mmio_sz))
            return false;
        if (spec.mmio_sz && !range_ok(spec.mmio_base, spec.mmio_sz))
            return false;
        if (spec.vars_sz && !spec.fw_sz)
            return false;

        uint64_t low_sz = spec.ram_sz;
        uint64_t high_base = 0;
        uint64_t high_sz = 0;
        if (spec.mmio_sz && spec.ram_sz > spec.mmio_base) {
            low_sz = spec.mmio_base;
            high_base = spec.mmio_base + spec.mmio_sz;
            high_sz = spec.ram_sz - low_sz;
            if (!range_ok(high_base, high_sz))
                return false;
        }

        uint64_t fw_gpa = 0;
        uint64_t fw_sz = 0;
        uint64_t vars_gpa = 0;
        uint64_t vars_sz = 0;
        if (spec.fw_sz) {
            fw_sz = static_cast<uint64_t>(spec.fw_sz);
            if (!page_aligned(fw_sz) || fw_sz > kTop4GiB)
                return false;
            fw_gpa = kTop4GiB - fw_sz;
            if (low_sz > fw_gpa)
                return false;
            if (high_sz && high_base < kTop4GiB && high_base + high_sz > fw_gpa)
                return false;

            if (spec.vars_sz) {
                vars_sz = static_cast<uint64_t>(spec.vars_sz);
                if (!page_aligned(vars_sz) || vars_sz > fw_gpa)
                    return false;
                vars_gpa = fw_gpa - vars_sz;
                if (low_sz > vars_gpa)
                    return false;
                if (high_sz && high_base < fw_gpa && high_base + high_sz > vars_gpa)
                    return false;
            }
        }

        out.low_ram_base = 0;
        out.low_ram_sz = low_sz;
        out.high_ram_base = high_base;
        out.high_ram_sz = high_sz;
        out.fw_gpa = fw_gpa;
        out.fw_sz = fw_sz;
        out.vars_gpa = vars_gpa;
        out.vars_sz = vars_sz;
        return true;
    }

    bool pc_board::load_image(const hv_phys_ext &ext, const void *img, size_t sz,
                              host_phys_write_fn write_fn, void *write_ctx) noexcept {
        if (!img || !sz || !write_fn || !page_aligned(sz))
            return false;
        if (ext.size < static_cast<uint64_t>(sz) || !page_aligned(ext.size))
            return false;

        const auto *src = static_cast<const uint8_t *>(img);
        const size_t pages = sz / kPageSize;
        for (size_t i = 0; i < pages; ++i) {
            uint64_t hpa = 0;
            if (ext.pages) {
                hpa = ext.pages[i];
                if (!hpa)
                    return false;
            } else {
                const uint64_t off = static_cast<uint64_t>(i) * kPageSize;
                if (!ext.hpa || ext.hpa > UINT64_MAX - off)
                    return false;
                hpa = ext.hpa + off;
            }
            if (!write_fn(write_ctx, hpa, src + i * kPageSize, kPageSize))
                return false;
        }
        return true;
    }

    bool pc_board::register_firmware(bus &b, uint64_t rom_base, uint64_t rom_size,
                                     pc_firmware_state &state) noexcept {
        if (state.active())
            return false;
        if (rom_size > 0) {
            if (!page_aligned(rom_base) || !page_aligned(rom_size) || !range_ok(rom_base, rom_size))
                return false;
        } else if (rom_base != 0) {
            return false;
        }
        if (!vm_devices::register_port92(b))
            return false;
        state.port92_registered = true;
        if (!vm_devices::register_cpuhp_absent(b)) {
            (void)unregister_firmware(b, state);
            return false;
        }
        state.cpuhp_registered = true;
        if (!vm_devices::register_tpm_absent(b)) {
            (void)unregister_firmware(b, state);
            return false;
        }
        state.tpm_registered = true;
        if (rom_size > 0) {
            if (!vm_devices::register_rom_write_ignore(b, rom_base, rom_size)) {
                (void)unregister_firmware(b, state);
                return false;
            }
            state.rom_write_ignore_registered = true;
            state.rom_base = rom_base;
            state.rom_size = rom_size;
        }
        return true;
    }

    bool pc_board::unregister_firmware(bus &b, pc_firmware_state &state) noexcept {
        if (state.rom_write_ignore_registered) {
            if (vm_devices::unregister_rom_write_ignore(b, state.rom_base, state.rom_size)) {
                state.rom_write_ignore_registered = false;
                state.rom_base = 0;
                state.rom_size = 0;
            }
        }
        if (state.tpm_registered) {
            if (vm_devices::unregister_tpm_absent(b))
                state.tpm_registered = false;
        }
        if (state.cpuhp_registered) {
            if (vm_devices::unregister_cpuhp_absent(b))
                state.cpuhp_registered = false;
        }
        if (state.port92_registered) {
            if (vm_devices::unregister_port92(b))
                state.port92_registered = false;
        }
        return !state.active();
    }

}  // namespace syle
