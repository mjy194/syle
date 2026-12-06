#ifndef SYLE_VM_BUS_BINDING_HPP
#define SYLE_VM_BUS_BINDING_HPP

#include "bus.hpp"

namespace syle::vm_detail {

    /* Private adapter for existing device and retirement services. The bus
     * borrows this binding only while the caller owns its device context. */
    struct bus_binding {
            using access = bool (*)(const bus_binding &, uint64_t, uint8_t, bool, uint64_t &) noexcept;
            void *context{};
            access port_access{}, ioapic{}, hpet{}, passthrough{};
            bool (*claims_mmio)(const bus_binding &, uint64_t) noexcept {};
            bool (*claims_pci)(const bus_binding &, uint8_t) noexcept {};
            bool (*virtual_cfg)(const bus_binding &, uint8_t, uint16_t, uint8_t, bool, uint64_t &) noexcept {};
            bool (*physical_cfg)(const bus_binding &, uint8_t, uint16_t, uint8_t, bool, uint64_t &) noexcept {};
            bool (*peek_irq)(const bus_binding &, uint8_t &, uint8_t &) noexcept {};
            bool (*advance)(const bus_binding &, uint64_t) noexcept {};
            bool *tick_failed{};

            void bind(bus &b) const & noexcept {
                b._binding = this;
            }
            void bind(bus &) const && = delete;
    };

}  // namespace syle::vm_detail

#endif
