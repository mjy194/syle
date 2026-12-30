#ifndef SYLE_VM_DEVICES_FW_DEVS_HPP
#define SYLE_VM_DEVICES_FW_DEVS_HPP

#include <stddef.h>
#include <stdint.h>

#include "dev_ops.hpp"
#include "../plat_conf.h"

namespace syle {
    class bus;
}

namespace syle::vm_devices {

    /* Core stateless firmware stub & absent-device logic.
     * Kept inline/constexpr so standalone C ABI shims share a single source of truth
     * without introducing extra link dependencies for minimal host tests. */

    inline constexpr bool fw_port92_io(uint16_t port, unsigned width, bool input, uint64_t &rax,
                                       const plat_conf &cfg = {}) noexcept {
        if (port != cfg.port92_port || width != 1u)
            return false;
        if (!input)
            return static_cast<uint8_t>(rax) == 2u;
        rax = (rax & ~UINT64_C(0xff)) | UINT64_C(2);
        return true;
    }

    inline constexpr bool fw_cpuhp_absent_io(uint16_t port, unsigned width, bool input, uint64_t &rax,
                                             const plat_conf &cfg = {}) noexcept {
        if (port == cfg.cpuhp_base_port && width == 4u) {
            if (input) {
                rax = UINT64_C(0xffffffff);
                return true;
            }
            return static_cast<uint32_t>(rax) == 0u;
        }
        return port == cfg.cpuhp_cmd_port && width == 1u && !input && static_cast<uint8_t>(rax) == 0u;
    }

    inline constexpr bool fw_tpm_absent_mmio(uint64_t gpa, unsigned width, bool write, uint64_t &value,
                                             const plat_conf &cfg = {}) noexcept {
        if (gpa != cfg.tpm_mmio_base || width != 1u || write)
            return false;
        value = UINT64_C(0xff);
        return true;
    }

    inline constexpr bool fw_platform_id_read(uint32_t signature, uint32_t msr, uint64_t &value) noexcept {
        if (signature != UINT32_C(0x0600) || msr != UINT32_C(0x17))
            return false;
        value = 0;
        return true;
    }

    /* Unified zero-vtable dev_ops descriptors for syle::bus registration. */
    [[nodiscard]] const dev_ops &fw_port92_ops() noexcept;
    [[nodiscard]] const dev_ops &fw_cpuhp_absent_ops() noexcept;
    [[nodiscard]] const dev_ops &fw_tpm_absent_ops() noexcept;

    /* Individual and atomic-rollback pack registration helpers on syle::bus. */
    [[nodiscard]] bool register_port92(bus &b) noexcept;
    [[nodiscard]] bool unregister_port92(bus &b) noexcept;

    [[nodiscard]] bool register_cpuhp_absent(bus &b) noexcept;
    [[nodiscard]] bool unregister_cpuhp_absent(bus &b) noexcept;

    [[nodiscard]] bool register_tpm_absent(bus &b) noexcept;
    [[nodiscard]] bool unregister_tpm_absent(bus &b) noexcept;

    /* Registers Port 92 (0x92), CPU hotplug absent (0xaf00..0xaf05), and TPM absent (0xfed40000).
     * Rolls back all partial registrations on failure. */
    [[nodiscard]] bool register_firmware_stubs(bus &b) noexcept;
    void unregister_firmware_stubs(bus &b) noexcept;

    /* Absorbs guest writes to read-only firmware ROM ranges (e.g. OVMF CFI flash probe). */
    [[nodiscard]] bool register_rom_write_ignore(bus &b, uint64_t base, uint64_t size) noexcept;
    [[nodiscard]] bool unregister_rom_write_ignore(bus &b, uint64_t base, uint64_t size) noexcept;

}  // namespace syle::vm_devices

#endif /* SYLE_VM_DEVICES_FW_DEVS_HPP */
