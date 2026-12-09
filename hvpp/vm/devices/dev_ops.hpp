#ifndef SYLE_VM_DEVICES_DEV_OPS_HPP
#define SYLE_VM_DEVICES_DEV_OPS_HPP

#include <stddef.h>
#include <stdint.h>

namespace syle {

    /* Pure function-pointer device contract (zero vtable, zero RTTI, zero heap).
     * Any unimplemented callback may be left nullptr. */
    struct dev_ops {
            bool (*pio)(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {};
            bool (*mmio)(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {};
            bool (*pci_cfg)(void *ctx, uint8_t dev, uint16_t off, uint8_t width, bool write,
                            uint64_t &val) noexcept {};
            bool (*tick)(void *ctx, uint64_t now_ns) noexcept {};
            bool (*poll_irq)(void *ctx, uint8_t &vec, uint8_t &dest) noexcept {};
            bool (*try_close)(void *ctx) noexcept {};
    };

}  // namespace syle

#endif /* SYLE_VM_DEVICES_DEV_OPS_HPP */
