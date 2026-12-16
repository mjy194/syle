#ifndef SYLE_VM_BUS_HPP
#define SYLE_VM_BUS_HPP

#include <stddef.h>
#include <stdint.h>

#include "../support/aperture_gate.hpp"
#include "devices/dev_ops.hpp"

namespace syle {

    class exit_dispatcher;
    class vcpu;
    class vm;
    class pt_bar_routes;
    struct pt_bar;

    namespace vm_detail {
        struct bus_binding;
    }

    /* A non-owning, synchronously bound VM device bus with fixed-capacity
     * table-driven PIO, MMIO, PCI config, and device lifecycle registration. */
    class bus final {
        public:
            static constexpr size_t kMaxPioRanges = 32;
            static constexpr size_t kMaxMmioRanges = 24;
            static constexpr size_t kMaxPciDevs = 32;
            static constexpr size_t kMaxDevices = 32;

            struct staged_pio {
                    void *ctx{};
                    void (*commit_fn)(void *, uint64_t, bool) noexcept {};
                    uint64_t token{};
                    bool active{};
            };

            constexpr bus() noexcept = default;
            bus(const bus &) = delete;
            bus &operator=(const bus &) = delete;

            [[nodiscard]] bool register_pio(uint16_t base, uint32_t size, void *ctx, const dev_ops *ops) noexcept;
            [[nodiscard]] bool unregister_pio(uint16_t base, uint32_t size, const void *ctx) noexcept;

            [[nodiscard]] bool register_mmio(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops) noexcept;
            // Explicit emulated device only; not visible through legacy mmio().
            // Context and ops stay resident until deregistration or successful close.
            [[nodiscard]] bool register_static_mmio(uint64_t base, uint64_t size, void *ctx,
                                                   const dev_ops *ops) noexcept;
            [[nodiscard]] bool unregister_mmio(uint64_t base, uint64_t size, const void *ctx) noexcept;

            [[nodiscard]] bool register_pci(uint8_t dev, void *ctx, const dev_ops *ops) noexcept;
            [[nodiscard]] bool unregister_pci(uint8_t dev, const void *ctx) noexcept;

            [[nodiscard]] bool register_device(void *ctx, const dev_ops *ops) noexcept;
            [[nodiscard]] bool unregister_device(const void *ctx, const dev_ops *ops) noexcept;

            /* Attempt fail-closed teardown on all registered lifecycle devices.
             * Devices whose try_close() returns false are retained (with their
             * owned routes) for retry/quarantine. Closed devices have their owned
             * PIO/MMIO/PCI routes removed; once all close, route-only entries clear.
             * Live passthrough BAR claims must finish through their owner first. */
            [[nodiscard]] bool try_close_all() noexcept {
                detail::aperture_edit edit(_aperture);
                if (!edit || _pt_bar_leases || _closing_all)
                    return false;
                _closing_all = true;
                bool all_ok = true;
                for (size_t i = 0; i < kMaxDevices; ++i) {
                    if (!_devs[i].active)
                        continue;
                    if (_devs[i].ops->try_close && !_devs[i].ops->try_close(_devs[i].ctx)) {
                        all_ok = false;
                        continue;
                    }
                    const void *const ctx = _devs[i].ctx;
                    const dev_ops *const ops = _devs[i].ops;
                    _devs[i] = {};
                    for (size_t j = 0; j < kMaxPioRanges; ++j) {
                        if (_pio[j].active && _pio[j].ctx == ctx && _pio[j].ops == ops)
                            _pio[j] = {};
                    }
                    for (size_t j = 0; j < kMaxMmioRanges; ++j) {
                        if (_mmio[j].active && _mmio[j].ctx == ctx && _mmio[j].ops == ops)
                            _mmio[j] = {};
                    }
                    for (size_t j = 0; j < kMaxPciDevs; ++j) {
                        if (_pci[j].active && _pci[j].ctx == ctx && _pci[j].ops == ops)
                            _pci[j] = {};
                    }
                }
                if (all_ok) {
                    for (size_t j = 0; j < kMaxPioRanges; ++j)
                        _pio[j] = {};
                    for (size_t j = 0; j < kMaxMmioRanges; ++j)
                        _mmio[j] = {};
                    for (size_t j = 0; j < kMaxPciDevs; ++j)
                        _pci[j] = {};
                }
                _closing_all = false;
                return all_ok;
            }

            [[nodiscard]] size_t pio_count() const noexcept;
            [[nodiscard]] size_t mmio_count() const noexcept;
            [[nodiscard]] size_t pci_count() const noexcept;
            [[nodiscard]] size_t device_count() const noexcept;
            [[nodiscard]] bool tick_failed() const noexcept;

            [[nodiscard]] bool pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] io_status pio_tx(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] io_status pio_stage(uint16_t port, uint8_t w, bool wr, uint64_t &val,
                                              staged_pio &out_tx, bool &used_staging) noexcept;
            void pio_finish(staged_pio &tx, bool publish) noexcept;

            [[nodiscard]] bool mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] io_status mmio_tx(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] bool pci_cfg(uint8_t dev, uint16_t off, uint8_t w, bool wr, uint64_t &val) noexcept;

            /* Peek at the next eligible IRQ. The vCPU owns acknowledgement and retirement. */
            bool poll_irq(uint8_t &vec, uint8_t &dest) noexcept;
            void tick(uint64_t now) noexcept;

        private:
            struct pio_entry {
                    uint16_t base{};
                    uint32_t size{};
                    bool active{};
                    void *ctx{};
                    const dev_ops *ops{};
            };

            struct mmio_entry {
                    uint64_t base{};
                    uint64_t size{};
                    bool active{}, static_only{};
                    void *ctx{};
                    const dev_ops *ops{};
                    const pt_bar *bar_identity{};
            };

            struct pci_entry {
                    bool active{};
                    void *ctx{};
                    const dev_ops *ops{};
            };

            struct dev_entry {
                    bool active{};
                    void *ctx{};
                    const dev_ops *ops{};
            };

            friend struct vm_detail::bus_binding;
            friend class vcpu;
            friend class vm;
            friend class pt_bar_routes;
            constexpr explicit bus(detail::aperture_gate &aperture) noexcept : _aperture(&aperture) {}

            [[nodiscard]] bool register_mmio_impl(uint64_t base, uint64_t size, void *ctx,
                                                 const dev_ops *ops, bool static_only,
                                                 const pt_bar *bar_identity = nullptr) noexcept;
            [[nodiscard]] const mmio_entry *static_mmio_route(uint64_t gpa, uint8_t width) const noexcept;

            struct exit_request;
            void retire_device_exit(exit_request &) noexcept;
            exit_dispatcher *_exit_dispatch{};
            const vm_detail::bus_binding *_binding{};
            detail::aperture_gate *_aperture{};
            pio_entry _pio[kMaxPioRanges]{};
            mmio_entry _mmio[kMaxMmioRanges]{};
            pci_entry _pci[kMaxPciDevs]{};
            dev_entry _devs[kMaxDevices]{};
            size_t _pt_bar_leases{};
            bool _closing_all{}, _tick_failed{};
    };

}  // namespace syle

#endif
