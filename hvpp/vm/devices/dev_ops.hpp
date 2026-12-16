#ifndef SYLE_VM_DEVICES_DEV_OPS_HPP
#define SYLE_VM_DEVICES_DEV_OPS_HPP

#include <stddef.h>
#include <stdint.h>

namespace syle {

    /* Explicit transaction outcome for PIO/MMIO callbacks.
     * - ok:       transaction completed cleanly.
     * - rejected: clean pre-effect rejection; guaranteed ZERO observable device
     *             side effect (safe to leave RIP unchanged or roll back registers
     *             without latching a sticky vCPU fault).
     * - fault:    device mutated or entered an uncertain state; caller MUST latch
     *             a sticky vCPU fault and must not replay the instruction. */
    enum class io_status : uint8_t {
        ok = 0,
        rejected = 1,
        fault = 2,
    };

    /* Pure function-pointer device contract (zero vtable, zero RTTI, zero heap).
     * Any unimplemented callback may be left nullptr.
     *
     * Legacy bool pio()/mmio() callbacks do not distinguish pre-effect rejection
     * from post-effect failure; syle::bus treats false from legacy bool callbacks
     * and legacy bool bus_binding hooks fail-closed as io_status::fault. Devices
     * that guarantee pre-effect rejection must implement pio_tx()/mmio_tx() or
     * pio_stage()/pio_commit() and return io_status::rejected explicitly.
     *
     * Pure-state PIO devices that support two-phase stage -> commit_rip -> publish
     * implement both pio_stage() and pio_commit(): pio_stage() must not mutate
     * live device state, and pio_commit(..., true/false) publishes or discards the
     * staged transaction after vCPU register commit succeeds or fails. */
    struct dev_ops {
            bool (*pio)(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {};
            bool (*mmio)(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {};
            bool (*pci_cfg)(void *ctx, uint8_t dev, uint16_t off, uint8_t width, bool write,
                            uint64_t &val) noexcept {};
            bool (*tick)(void *ctx, uint64_t now_ns) noexcept {};
            bool (*poll_irq)(void *ctx, uint8_t &vec, uint8_t &dest) noexcept {};
            bool (*try_close)(void *ctx) noexcept {};

            io_status (*pio_stage)(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val,
                                   uint64_t &token) noexcept {};
            void (*pio_commit)(void *ctx, uint64_t token, bool publish) noexcept {};
            io_status (*pio_tx)(void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept {};
            io_status (*mmio_tx)(void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept {};
    };

}  // namespace syle

#endif /* SYLE_VM_DEVICES_DEV_OPS_HPP */
